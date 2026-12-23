// HTTP media server implementation and stream handling.

package mediaserver

import (
	"context"
	_ "embed"
	"encoding/json"
	"errors"
	"fmt"
	"log/slog"
	"net"
	"net/http"
	"os"
	"path"
	"path/filepath"
	"strconv"
	"strings"
	"sync"
	"time"
)

//go:embed ui.html
var uiHTML []byte

// The browser player for engines without native HLS (Chrome, Firefox). Vendored
// unmodified apart from the version banner; see hls.min.js.
//
//go:embed hls.min.js
var hlsJS []byte

// probeMaxCacheEntries bounds the probe cache. Evicting the least recently used
// entry instead of clearing the map keeps a re-browsed season from spawning
// ffprobe for every file again.
const probeMaxCacheEntries = 64

type cachedProbe struct {
	size    int64
	modTime int64
	used    uint64
	result  ProbeResult
}

func (ms *mediaServer) touchProbeLocked() uint64 {
	ms.probeClock++
	return ms.probeClock
}

func (ms *mediaServer) touchFrameLocked() uint64 {
	ms.frameClock++
	return ms.frameClock
}

// evictLeastUsed drops a single entry: the one whose stamp is oldest.
func evictLeastUsed[V any](entries map[string]V, used func(V) uint64) {
	var oldestKey string
	var oldest uint64
	found := false
	for key, entry := range entries {
		if !found || used(entry) < oldest {
			oldestKey, oldest, found = key, used(entry), true
		}
	}
	if found {
		delete(entries, oldestKey)
	}
}

type mediaServer struct {
	port       int
	listener   net.Listener
	httpServer *http.Server
	transcoder *transcodeManager
	watchlist  *watchlistClient
	probeMu    sync.Mutex
	probeClock uint64
	probeCache map[string]cachedProbe
	frameMu    sync.Mutex
	frameClock uint64
	frameCache map[string]cachedFrame
	frameSem   chan struct{}
}

func startMediaServer(ctx context.Context, port int) (*mediaServer, error) {
	if port <= 0 || port >= 65536 {
		port = defaultPort
	}
	listenConfig := net.ListenConfig{}
	listener, err := listenConfig.Listen(ctx, "tcp", fmt.Sprintf("0.0.0.0:%d", port))
	if err != nil {
		preferredErr := err
		listener, err = listenConfig.Listen(ctx, "tcp", "0.0.0.0:0")
		if err != nil {
			return nil, fmt.Errorf("listen media server: %w", err)
		}
		boundPort := 0
		if addr, ok := listener.Addr().(*net.TCPAddr); ok {
			boundPort = addr.Port
		}
		slog.Warn("mediaserver: preferred port unavailable, using ephemeral port",
			"preferred", port, "bound", boundPort, "error", preferredErr)
	}

	tcpAddr, ok := listener.Addr().(*net.TCPAddr)
	if !ok {
		_ = listener.Close()
		return nil, errors.New("unexpected listener address type")
	}

	ms := &mediaServer{
		port:       tcpAddr.Port,
		listener:   listener,
		transcoder: newTranscodeManager(""),
		watchlist:  newWatchlistClient("", nil),
		probeCache: make(map[string]cachedProbe),
		frameCache: make(map[string]cachedFrame),
		frameSem:   make(chan struct{}, frameConcurrency),
	}

	mux := http.NewServeMux()
	mux.HandleFunc("GET /{$}", ms.handleUI)
	mux.HandleFunc("GET /recent", ms.handleRecentPage)
	mux.HandleFunc("GET /dir/{root}", ms.handleDirPage)
	mux.HandleFunc("GET /dir/{root}/{path...}", ms.handleDirPage)
	mux.HandleFunc("GET /watch/{root}/{path...}", ms.handleWatchPage)
	mux.HandleFunc("GET /api/roots", ms.handleRoots)
	mux.HandleFunc("GET /api/browse", ms.handleBrowse)
	mux.HandleFunc("GET /api/watchlist/recent", ms.handleWatchlistRecent)
	mux.HandleFunc("GET /api/frame", ms.handleFrame)
	mux.HandleFunc("GET /api/probe", ms.handleProbe)
	mux.HandleFunc("GET /raw", ms.handleRaw)
	mux.HandleFunc("GET /api/stream/start", ms.handleStreamStart)
	mux.HandleFunc("POST /api/stream/stop", ms.handleStreamStop)
	mux.HandleFunc("GET /hls/{session}/{file}", ms.handleHLSFile)
	mux.HandleFunc("GET /player.js", ms.handlePlayerScript)

	ms.httpServer = &http.Server{
		Handler:           mux,
		ReadHeaderTimeout: 5 * time.Second,
		IdleTimeout:       30 * time.Second,
	}

	go func() {
		if err := ms.httpServer.Serve(listener); err != nil &&
			!errors.Is(err, http.ErrServerClosed) && !errors.Is(err, net.ErrClosed) {
			slog.Error("mediaserver: HTTP server stopped unexpectedly", "error", err)
		}
	}()
	return ms, nil
}

func (ms *mediaServer) stop() {
	if ms == nil {
		return
	}
	ctx, cancel := context.WithTimeout(context.Background(), 3*time.Second)
	defer cancel()
	if ms.httpServer != nil {
		_ = ms.httpServer.Shutdown(ctx)
		_ = ms.httpServer.Close()
	}
	if ms.listener != nil {
		_ = ms.listener.Close()
	}
	if ms.transcoder != nil {
		ms.transcoder.Close()
	}
	if ms.watchlist != nil {
		ms.watchlist.close()
	}
	ms.probeMu.Lock()
	ms.probeCache = nil
	ms.probeMu.Unlock()
	ms.frameMu.Lock()
	ms.frameCache = nil
	ms.frameMu.Unlock()
}

func (ms *mediaServer) cachedProbeFile(ctx context.Context, filePath string, info os.FileInfo) (ProbeResult, error) {
	modNano := info.ModTime().UnixNano()
	size := info.Size()

	ms.probeMu.Lock()
	if cached, ok := ms.probeCache[filePath]; ok && cached.size == size && cached.modTime == modNano {
		cached.used = ms.touchProbeLocked()
		ms.probeCache[filePath] = cached
		ms.probeMu.Unlock()
		return cached.result, nil
	}
	ms.probeMu.Unlock()

	probe, err := probeMediaFile(ctx, filePath)
	if err != nil {
		return ProbeResult{}, err
	}

	ms.probeMu.Lock()
	if ms.probeCache != nil {
		if len(ms.probeCache) >= probeMaxCacheEntries {
			evictLeastUsed(ms.probeCache, func(entry cachedProbe) uint64 { return entry.used })
		}
		ms.probeCache[filePath] = cachedProbe{size: size, modTime: modNano, used: ms.touchProbeLocked(), result: probe}
	}
	ms.probeMu.Unlock()
	return probe, nil
}

func dirPageURL(rootIdx int, relPath string) string {
	base := "/dir/" + strconv.Itoa(rootIdx)
	clean := strings.TrimPrefix(path.Clean("/"+strings.ReplaceAll(strings.TrimSpace(relPath), "\\", "/")), "/")
	if clean == "" {
		return base
	}
	parts := strings.Split(clean, "/")
	for i, part := range parts {
		parts[i] = urlQueryEscape(part)
	}
	return base + "/" + strings.Join(parts, "/")
}

func (ms *mediaServer) handleUI(w http.ResponseWriter, _ *http.Request) {
	w.Header().Set("Content-Type", "text/html; charset=utf-8")
	w.Header().Set("Cache-Control", "no-cache")
	_, _ = w.Write(uiHTML)
}

func (ms *mediaServer) handleRecentPage(w http.ResponseWriter, r *http.Request) {
	ms.handleUI(w, r)
}

func (ms *mediaServer) handleWatchlistRecent(w http.ResponseWriter, r *http.Request) {
	wctx, cancel := context.WithTimeout(r.Context(), watchlistFetchTimeout)
	defer cancel()
	if ms.watchlist == nil {
		writeJSON(w, http.StatusOK, RecentWatchResponse{Available: false, Items: []RecentWatchItem{}})
		return
	}
	writeJSON(w, http.StatusOK, ms.watchlist.recentItems(wctx))
}

func (ms *mediaServer) handleDirPage(w http.ResponseWriter, r *http.Request) {
	rootIdx, err := strconv.Atoi(r.PathValue("root"))
	if err != nil {
		http.Redirect(w, r, "/", http.StatusFound)
		return
	}
	relPath := strings.TrimSpace(r.PathValue("path"))
	_, _, info, err := resolveMediaPath(rootIdx, relPath)
	if err != nil || !info.IsDir() {
		http.Redirect(w, r, "/", http.StatusFound)
		return
	}
	ms.handleUI(w, r)
}

func (ms *mediaServer) handleWatchPage(w http.ResponseWriter, r *http.Request) {
	rootIdx, err := strconv.Atoi(r.PathValue("root"))
	if err != nil {
		http.Redirect(w, r, "/", http.StatusFound)
		return
	}
	relPath := strings.TrimSpace(r.PathValue("path"))
	_, _, info, err := resolveMediaPath(rootIdx, relPath)
	if err == nil && !info.IsDir() && isVideoFileName(info.Name()) {
		ms.handleUI(w, r)
		return
	}
	cleanRel := strings.TrimPrefix(path.Clean("/"+strings.ReplaceAll(relPath, "\\", "/")), "/")
	parentRel := path.Dir(cleanRel)
	if parentRel == "." {
		parentRel = ""
	}
	if _, _, parentInfo, parentErr := resolveMediaPath(rootIdx, parentRel); parentErr == nil && parentInfo.IsDir() {
		// Target is built from the already-validated root index and relative path,
		// never from a client-supplied URL.
		http.Redirect(w, r, dirPageURL(rootIdx, parentRel), http.StatusFound) // #nosec G710 -- internal target, not client supplied
		return
	}
	http.Redirect(w, r, "/", http.StatusFound)
}

func (ms *mediaServer) handleRoots(w http.ResponseWriter, _ *http.Request) {
	writeJSON(w, http.StatusOK, map[string]any{
		"roots": LoadAllMediaRoots(),
	})
}

func (ms *mediaServer) handleBrowse(w http.ResponseWriter, r *http.Request) {
	rootIdx, err := strconv.Atoi(r.URL.Query().Get("root"))
	if err != nil {
		writeJSONError(w, http.StatusBadRequest, "invalid root index")
		return
	}
	relPath := r.URL.Query().Get("path")
	resp, err := browseDirectory(rootIdx, relPath)
	if err != nil {
		writeJSONError(w, http.StatusBadRequest, err.Error())
		return
	}
	if ms.watchlist != nil {
		if _, absDir, info, resErr := resolveMediaPath(rootIdx, relPath); resErr == nil && info.IsDir() {
			wctx, cancel := context.WithTimeout(r.Context(), watchlistFetchTimeout)
			ms.watchlist.enrichBrowse(wctx, resp.Root, absDir, &resp)
			cancel()
		}
	}
	writeJSON(w, http.StatusOK, resp)
}

func (ms *mediaServer) handleProbe(w http.ResponseWriter, r *http.Request) {
	rootIdx, err := strconv.Atoi(r.URL.Query().Get("root"))
	if err != nil {
		writeJSONError(w, http.StatusBadRequest, "invalid root index")
		return
	}
	root, filePath, info, err := resolveMediaPath(rootIdx, r.URL.Query().Get("path"))
	if err != nil {
		writeJSONError(w, http.StatusNotFound, err.Error())
		return
	}
	if info.IsDir() || !isVideoFileName(info.Name()) {
		writeJSONError(w, http.StatusBadRequest, "target is not a video file")
		return
	}
	probe, err := ms.cachedProbeFile(r.Context(), filePath, info)
	if err != nil {
		writeJSONError(w, http.StatusInternalServerError, err.Error())
		return
	}
	if ms.watchlist != nil {
		wctx, cancel := context.WithTimeout(r.Context(), watchlistFetchTimeout)
		probe.WatchState, probe.ResumePosition = ms.watchlist.probeFileState(wctx, filePath, root.Path)
		cancel()
	}
	writeJSON(w, http.StatusOK, probe)
}

func (ms *mediaServer) handleRaw(w http.ResponseWriter, r *http.Request) {
	rootIdx, err := strconv.Atoi(r.URL.Query().Get("root"))
	if err != nil {
		http.Error(w, "invalid root index", http.StatusBadRequest)
		return
	}
	_, filePath, info, err := resolveMediaPath(rootIdx, r.URL.Query().Get("path"))
	if err != nil || info.IsDir() || !isVideoFileName(info.Name()) {
		http.NotFound(w, r)
		return
	}
	http.ServeFile(w, r, filePath)
}

func (ms *mediaServer) handleStreamStart(w http.ResponseWriter, r *http.Request) {
	q := r.URL.Query()
	rootIdx, err := strconv.Atoi(q.Get("root"))
	if err != nil {
		writeJSONError(w, http.StatusBadRequest, "invalid root index")
		return
	}
	relPath := q.Get("path")
	_, filePath, info, err := resolveMediaPath(rootIdx, relPath)
	if err != nil {
		writeJSONError(w, http.StatusNotFound, err.Error())
		return
	}
	if info.IsDir() || !isVideoFileName(info.Name()) {
		writeJSONError(w, http.StatusBadRequest, "target is not a video file")
		return
	}

	probe, err := ms.cachedProbeFile(r.Context(), filePath, info)
	if err != nil {
		writeJSONError(w, http.StatusInternalServerError, err.Error())
		return
	}

	startSec := 0.0
	if raw := strings.TrimSpace(q.Get("start")); raw != "" {
		if parsed, parseErr := strconv.ParseFloat(raw, 64); parseErr == nil && parsed > 0 {
			startSec = parsed
		}
	}
	audioIndex := -1
	if raw := strings.TrimSpace(q.Get("audio")); raw != "" {
		if parsed, parseErr := strconv.Atoi(raw); parseErr == nil && parsed >= 0 {
			audioIndex = parsed
		}
	}
	subIndex := -1
	if raw := strings.TrimSpace(q.Get("sub")); raw != "" {
		if parsed, parseErr := strconv.Atoi(raw); parseErr == nil && parsed >= 0 {
			subIndex = parsed
		}
	}
	quality := strings.TrimSpace(q.Get("quality"))
	if quality != "1080" {
		quality = "720"
	}

	if directPlayEligible(probe, audioIndex, subIndex, startSec) {
		writeJSON(w, http.StatusOK, map[string]any{
			"direct":   true,
			"url":      "/raw?root=" + strconv.Itoa(rootIdx) + "&path=" + urlQueryEscape(relPath),
			"offset":   0,
			"duration": probe.Duration,
		})
		return
	}

	req := transcodeRequest{
		FilePath:   filePath,
		Probe:      probe,
		StartSec:   startSec,
		AudioIndex: audioIndex,
		SubIndex:   subIndex,
		Quality:    quality,
		UseVAAPI:   ms.transcoder.useVAAPI,
	}
	sess, err := ms.transcoder.startSession(req)
	if err != nil {
		writeJSONError(w, http.StatusInternalServerError, err.Error())
		return
	}
	if err := sess.waitReady(r.Context()); err != nil {
		ms.transcoder.stopSession(sess.id)
		if r.Context().Err() == nil {
			slog.Warn("mediaserver: initial transcode failed, falling back", "error", err)
			switch {
			case req.UseVAAPI:
				req.UseVAAPI = false
			case req.SubIndex >= 0:
				req.SubIndex = -1
			default:
				writeJSONError(w, http.StatusInternalServerError, err.Error())
				return
			}
			sess, err = ms.transcoder.startSession(req)
			if err != nil {
				writeJSONError(w, http.StatusInternalServerError, err.Error())
				return
			}
			if retryErr := sess.waitReady(r.Context()); retryErr != nil {
				ms.transcoder.stopSession(sess.id)
				if req.SubIndex >= 0 {
					slog.Warn("mediaserver: subtitle burn failed on retry, trying without subtitles", "error", retryErr)
					req.SubIndex = -1
					sess, err = ms.transcoder.startSession(req)
					if err == nil && sess.waitReady(r.Context()) == nil {
						goto transcodeReady
					}
					if sess != nil {
						ms.transcoder.stopSession(sess.id)
					}
				}
				writeJSONError(w, http.StatusInternalServerError, retryErr.Error())
				return
			}
		} else {
			writeJSONError(w, http.StatusInternalServerError, err.Error())
			return
		}
	}
transcodeReady:

	writeJSON(w, http.StatusOK, map[string]any{
		"direct":   false,
		"session":  sess.id,
		"url":      "/hls/" + sess.id + "/index.m3u8",
		"offset":   startSec,
		"duration": probe.Duration,
	})
}

func (ms *mediaServer) handlePlayerScript(w http.ResponseWriter, r *http.Request) {
	w.Header().Set("Content-Type", "text/javascript; charset=utf-8")
	// The bundle ships inside the binary and changes only with a rebuild.
	w.Header().Set("Cache-Control", "public, max-age=86400")
	_, _ = w.Write(hlsJS)
}

func (ms *mediaServer) handleStreamStop(w http.ResponseWriter, r *http.Request) {
	if id := strings.TrimSpace(r.URL.Query().Get("session")); id != "" {
		ms.transcoder.stopSession(id)
	}
	w.WriteHeader(http.StatusNoContent)
}

func (ms *mediaServer) handleHLSFile(w http.ResponseWriter, r *http.Request) {
	sessionID := r.PathValue("session")
	fileName := filepath.Base(r.PathValue("file"))
	if sessionID == "" || fileName == "" || fileName == "." || fileName == ".." {
		http.NotFound(w, r)
		return
	}
	sess := ms.transcoder.getSession(sessionID)
	if sess == nil {
		http.NotFound(w, r)
		return
	}

	target := filepath.Join(sess.dir, fileName)
	if !pathWithin(sess.dir, target) {
		http.NotFound(w, r)
		return
	}
	if _, err := os.Stat(target); err != nil {
		http.NotFound(w, r)
		return
	}

	switch {
	case fileName == "index.m3u8":
		w.Header().Set("Content-Type", "application/vnd.apple.mpegurl")
		w.Header().Set("Cache-Control", "no-cache, no-store, must-revalidate")
	case strings.HasSuffix(fileName, ".ts"):
		sess.noteSegmentRequested(fileName)
		w.Header().Set("Content-Type", "video/mp2t")
		w.Header().Set("Cache-Control", "no-cache")
	default:
		http.NotFound(w, r)
		return
	}
	http.ServeFile(w, r, target)
}

func urlQueryEscape(s string) string {
	var b strings.Builder
	for i := 0; i < len(s); i++ {
		c := s[i]
		if (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
			c == '-' || c == '_' || c == '.' || c == '~' {
			b.WriteByte(c)
		} else {
			fmt.Fprintf(&b, "%%%02X", c)
		}
	}
	return b.String()
}

func writeJSON(w http.ResponseWriter, status int, value any) {
	w.Header().Set("Content-Type", "application/json; charset=utf-8")
	w.WriteHeader(status)
	_ = json.NewEncoder(w).Encode(value)
}

func writeJSONError(w http.ResponseWriter, status int, msg string) {
	writeJSON(w, status, map[string]string{"error": msg})
}
