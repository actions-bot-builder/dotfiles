// Extracted media-frame cache and HTTP frame handler.

package mediaserver

import (
	"bytes"
	"context"
	"errors"
	"fmt"
	"math"
	"net/http"
	"os/exec"
	"strconv"
	"strings"
	"time"
)

const (
	frameMaxCacheEntries = 32
	frameExtractTimeout  = 4 * time.Second
	frameConcurrency     = 1
)

// cachedFrame keeps the extracted JPEG with its last-use stamp, so the cache
// evicts one frame instead of clearing every preview on overflow.
type cachedFrame struct {
	data []byte
	used uint64
}

func (ms *mediaServer) handleFrame(w http.ResponseWriter, r *http.Request) {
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

	posSec := 0.0
	if raw := strings.TrimSpace(r.URL.Query().Get("t")); raw != "" {
		if parsed, parseErr := strconv.ParseFloat(raw, 64); parseErr == nil && parsed > 0 {
			posSec = parsed
		}
	}
	quantSec := int64(math.Round(posSec))
	cacheKey := fmt.Sprintf("%s|%d|%d|%d", filePath, info.Size(), info.ModTime().UnixNano(), quantSec)

	ms.frameMu.Lock()
	if cached, ok := ms.frameCache[cacheKey]; ok {
		cached.used = ms.touchFrameLocked()
		ms.frameCache[cacheKey] = cached
		ms.frameMu.Unlock()
		writeFrameJPEG(w, cached.data)
		return
	}
	ms.frameMu.Unlock()

	if ms.frameSem != nil {
		select {
		case ms.frameSem <- struct{}{}:
			defer func() { <-ms.frameSem }()
		case <-r.Context().Done():
			return
		}
	}

	ms.frameMu.Lock()
	if cached, ok := ms.frameCache[cacheKey]; ok {
		cached.used = ms.touchFrameLocked()
		ms.frameCache[cacheKey] = cached
		ms.frameMu.Unlock()
		writeFrameJPEG(w, cached.data)
		return
	}
	ms.frameMu.Unlock()

	data, err := extractFrameJPEG(r.Context(), filePath, posSec)
	if (err != nil || len(data) == 0) && posSec > 0 {
		data, err = extractFrameJPEG(r.Context(), filePath, 0)
	}
	if err != nil || len(data) == 0 {
		http.NotFound(w, r)
		return
	}

	ms.frameMu.Lock()
	if ms.frameCache != nil {
		if len(ms.frameCache) >= frameMaxCacheEntries {
			evictLeastUsed(ms.frameCache, func(entry cachedFrame) uint64 { return entry.used })
		}
		ms.frameCache[cacheKey] = cachedFrame{data: data, used: ms.touchFrameLocked()}
	}
	ms.frameMu.Unlock()

	writeFrameJPEG(w, data)
}

func writeFrameJPEG(w http.ResponseWriter, data []byte) {
	w.Header().Set("Content-Type", "image/jpeg")
	w.Header().Set("Cache-Control", "private, max-age=3600")
	_, _ = w.Write(data)
}

func extractFrameJPEG(ctx context.Context, filePath string, posSec float64) ([]byte, error) {
	if _, err := exec.LookPath("ffmpeg"); err != nil {
		return nil, errors.New("ffmpeg is not installed")
	}
	fctx, cancel := context.WithTimeout(ctx, frameExtractTimeout)
	defer cancel()

	args := []string{
		"-v", "error",
		"-threads", "1",
		"-noaccurate_seek",
	}
	if posSec > 0 {
		args = append(args, "-ss", strconv.FormatFloat(posSec, 'f', 2, 64))
	}
	args = append(args,
		"-i", filePath,
		"-frames:v", "1",
		"-an", "-sn", "-dn",
		"-vf", "scale=240:-2",
		"-q:v", "7",
		"-f", "image2pipe",
		"-vcodec", "mjpeg",
		"pipe:1",
	)
	cmd := exec.CommandContext(fctx, "ffmpeg", args...)
	var out bytes.Buffer
	cmd.Stdout = &out
	if err := cmd.Run(); err != nil {
		return nil, err
	}
	return out.Bytes(), nil
}
