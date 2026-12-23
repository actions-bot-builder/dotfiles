package mediaserver

import (
	"bytes"
	"context"
	"encoding/json"
	"fmt"
	"io"
	"net/http"
	"net/http/httptest"
	"os"
	"path/filepath"
	"strings"
	"testing"
	"time"

	watchlist "github.com/actions-bot-builder/dotfiles/watchlistd"
	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
)

func setupMediaSandbox(t *testing.T) (configHome, dataHome string) {
	t.Helper()
	root := t.TempDir()
	configHome = filepath.Join(root, "config")
	dataHome = filepath.Join(root, "data")
	t.Setenv("HOME", root)
	t.Setenv("XDG_CONFIG_HOME", configHome)
	t.Setenv("XDG_DATA_HOME", dataHome)
	return configHome, dataHome
}

func TestConfigLoadsMarkedAndExtraFolders(t *testing.T) {
	configHome, dataHome := setupMediaSandbox(t)

	markedDir := filepath.Join(t.TempDir(), "MarkedShows")
	extraDir := filepath.Join(t.TempDir(), "OneOffWatch")
	if err := os.MkdirAll(markedDir, 0o755); err != nil {
		t.Fatal(err)
	}
	if err := os.MkdirAll(extraDir, 0o755); err != nil {
		t.Fatal(err)
	}

	mymediaDir := filepath.Join(configHome, "mymedia")
	if err := os.MkdirAll(mymediaDir, 0o755); err != nil {
		t.Fatal(err)
	}
	markedJSON, _ := json.Marshal([]string{markedDir, filepath.Join(configHome, "nonexistent")})
	if err := os.WriteFile(filepath.Join(mymediaDir, "marked_folders.json"), markedJSON, 0o644); err != nil {
		t.Fatal(err)
	}

	_, added, err := AddExtraFolder(extraDir)
	if err != nil || !added {
		t.Fatalf("AddExtraFolder() = (%v, %v), want added=true, err=nil", added, err)
	}
	_, addedAgain, err := AddExtraFolder(extraDir)
	if err != nil || addedAgain {
		t.Fatalf("duplicate AddExtraFolder() = (%v, %v), want added=false, err=nil", addedAgain, err)
	}

	expectedConfigPath := filepath.Join(dataHome, "media-server", "config.json")
	if _, err := os.Stat(expectedConfigPath); err != nil {
		t.Fatalf("expected extra config at %s: %v", expectedConfigPath, err)
	}

	roots := LoadAllMediaRoots()
	if len(roots) != 2 {
		t.Fatalf("got %d roots, want 2: %+v", len(roots), roots)
	}
	if roots[0].Path != markedDir || roots[0].Extra {
		t.Fatalf("roots[0] = %+v, want markedDir with Extra=false", roots[0])
	}
	if roots[1].Path != extraDir || !roots[1].Extra {
		t.Fatalf("roots[1] = %+v, want extraDir with Extra=true", roots[1])
	}

	_, removed, err := RemoveExtraFolder(extraDir)
	if err != nil || !removed {
		t.Fatalf("RemoveExtraFolder() = (%v, %v), want removed=true", removed, err)
	}
	rootsAfter := LoadAllMediaRoots()
	if len(rootsAfter) != 1 || rootsAfter[0].Path != markedDir {
		t.Fatalf("unexpected roots after removal: %+v", rootsAfter)
	}
}

func TestBrowseAndPathTraversalGuard(t *testing.T) {
	configHome, _ := setupMediaSandbox(t)
	rootDir := filepath.Join(t.TempDir(), "Series")
	showDir := filepath.Join(rootDir, "Example Series J")
	outsideDir := filepath.Join(t.TempDir(), "Secret")
	if err := os.MkdirAll(showDir, 0o755); err != nil {
		t.Fatal(err)
	}
	if err := os.MkdirAll(outsideDir, 0o755); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(filepath.Join(showDir, "S01E01.mkv"), []byte("video"), 0o644); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(filepath.Join(showDir, "S01E02.mkv.!qb"), []byte("partial"), 0o644); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(filepath.Join(showDir, "notes.txt"), []byte("ignored"), 0o644); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(filepath.Join(outsideDir, "secret.mkv"), []byte("secret"), 0o644); err != nil {
		t.Fatal(err)
	}
	_ = os.Symlink(outsideDir, filepath.Join(rootDir, "EscapeLink"))

	mymediaDir := filepath.Join(configHome, "mymedia")
	if err := os.MkdirAll(mymediaDir, 0o755); err != nil {
		t.Fatal(err)
	}
	markedJSON, _ := json.Marshal([]string{rootDir})
	if err := os.WriteFile(filepath.Join(mymediaDir, "marked_folders.json"), markedJSON, 0o644); err != nil {
		t.Fatal(err)
	}

	resp, err := browseDirectory(0, "")
	if err != nil {
		t.Fatalf("browseDirectory root: %v", err)
	}
	if len(resp.Entries) != 1 || resp.Entries[0].Name != "Example Series J" || !resp.Entries[0].IsDir {
		t.Fatalf("unexpected root entries (symlink escape must be hidden): %+v", resp.Entries)
	}

	epResp, err := browseDirectory(0, "Example Series J")
	if err != nil {
		t.Fatalf("browseDirectory show: %v", err)
	}
	if len(epResp.Entries) != 1 || epResp.Entries[0].Name != "S01E01.mkv" {
		t.Fatalf("expected only completed video file S01E01.mkv, got %+v", epResp.Entries)
	}

	if _, _, _, err := resolveMediaPath(0, "../Secret/secret.mkv"); err == nil {
		t.Fatal("expected traversal path to be rejected")
	}
	if _, _, _, err := resolveMediaPath(0, "EscapeLink/secret.mkv"); err == nil {
		t.Fatal("expected symlink escaping root to be rejected")
	}
}

func TestParseProbeAndDirectPlayCompatibility(t *testing.T) {
	safeMP4 := `{
		"format": {"duration": "1420.5"},
		"streams": [
			{"index": 0, "codec_type": "video", "codec_name": "h264", "pix_fmt": "yuv420p", "width": 1920, "height": 1080},
			{"index": 1, "codec_type": "audio", "codec_name": "aac", "channels": 2, "tags": {"language": "jpn"}}
		]
	}`
	mp4Probe, err := parseProbeOutput("/shows/Ep01.mp4", []byte(safeMP4))
	if err != nil {
		t.Fatal(err)
	}
	if !mp4Probe.CanDirectPlay || !mp4Probe.CanCopyVideo {
		t.Fatalf("expected h264+aac .mp4 to direct play: %+v", mp4Probe)
	}

	mkvSameCodecs, err := parseProbeOutput("/shows/Ep01.mkv", []byte(safeMP4))
	if err != nil {
		t.Fatal(err)
	}
	if mkvSameCodecs.CanDirectPlay || !mkvSameCodecs.CanCopyVideo {
		t.Fatalf("expected .mkv to disallow direct play on iOS 10 but allow video stream copy: %+v", mkvSameCodecs)
	}

	// One decodable track must not make the whole file direct-playable: a
	// browser can pick the 5.1 EAC3 track and get no audio at all.
	mixedAudio := `{
		"format": {"duration": "1420.5"},
		"streams": [
			{"index": 0, "codec_type": "video", "codec_name": "h264", "pix_fmt": "yuv420p", "width": 1920, "height": 1080},
			{"index": 1, "codec_type": "audio", "codec_name": "aac", "channels": 2},
			{"index": 2, "codec_type": "audio", "codec_name": "eac3", "channels": 6}
		]
	}`
	mixedProbe, err := parseProbeOutput("/shows/Ep01.mp4", []byte(mixedAudio))
	if err != nil {
		t.Fatal(err)
	}
	if mixedProbe.CanDirectPlay {
		t.Fatalf("expected mixed AAC/EAC3 to require transcoding: %+v", mixedProbe)
	}

	hevc10Bit := `{
		"format": {"duration": "1440.0"},
		"streams": [
			{"index": 0, "codec_type": "video", "codec_name": "hevc", "pix_fmt": "yuv420p10le", "width": 1920, "height": 1080},
			{"index": 1, "codec_type": "audio", "codec_name": "opus", "channels": 2, "tags": {"language": "jpn"}},
			{"index": 2, "codec_type": "subtitle", "codec_name": "ass", "tags": {"language": "eng", "title": "Signs"}}
		]
	}`
	hevcProbe, err := parseProbeOutput("/shows/Example Series K - S03E14v2.mkv", []byte(hevc10Bit))
	if err != nil {
		t.Fatal(err)
	}
	if hevcProbe.CanDirectPlay || hevcProbe.CanCopyVideo {
		t.Fatalf("expected HEVC 10-bit to require transcoding: %+v", hevcProbe)
	}
	if len(hevcProbe.SubtitleTracks) != 1 || hevcProbe.SubtitleTracks[0].SubIndex != 0 {
		t.Fatalf("unexpected subtitle tracks: %+v", hevcProbe.SubtitleTracks)
	}
}

func TestBuildFFmpegHLSArgsEscapesAnimeFilenamesAndUsesRAM(t *testing.T) {
	path := "/media/example/[ExampleGroup] Show: Part 1 [1080p]/Ep'01.mkv"
	escaped := escapeFFmpegFilterPath(path)
	if strings.Contains(escaped, " '") || !strings.Contains(escaped, `\[ExampleGroup\]`) || !strings.Contains(escaped, `\:`) || !strings.Contains(escaped, `\'`) {
		t.Fatalf("unexpected escaped filter path: %q", escaped)
	}

	req := transcodeRequest{
		FilePath: path,
		Probe: ProbeResult{
			VideoCodec:     "hevc",
			PixFmt:         "yuv420p10le",
			Height:         1080,
			AudioTracks:    []AudioTrack{{StreamIndex: 1, Codec: "opus", Channels: 2}},
			SubtitleTracks: []SubtitleTrack{{StreamIndex: 2, SubIndex: 0, Codec: "ass"}},
		},
		StartSec:   120,
		AudioIndex: 1,
		SubIndex:   0,
		Quality:    "720",
	}

	args := buildFFmpegHLSArgs(req, "/dev/shm/mytoolbox-media-server/abc", path)
	joined := strings.Join(args, " ")
	for _, want := range []string{
		"-ss 120.00 -copyts",
		"subtitles=filename='" + escaped + "':si=0",
		"setpts=PTS-STARTPTS",
		"-c:v libx264",
		"-preset superfast",
		"-pix_fmt yuv420p",
		"-c:a aac",
		"-hls_time 2",
		"-hls_flags delete_segments+temp_file",
		"/dev/shm/mytoolbox-media-server/abc/index.m3u8",
	} {
		if !strings.Contains(joined, want) {
			t.Fatalf("ffmpeg args missing %q:\n%s", want, joined)
		}
	}

	req.UseVAAPI = true
	vaapiJoined := strings.Join(buildFFmpegHLSArgs(req, "/dev/shm/mytoolbox-media-server/abc", path), " ")
	for _, want := range []string{
		"-init_hw_device vaapi=va:/dev/dri/renderD128",
		"format=nv12,hwupload",
		"-c:v h264_vaapi",
	} {
		if !strings.Contains(vaapiJoined, want) {
			t.Fatalf("vaapi ffmpeg args missing %q:\n%s", want, vaapiJoined)
		}
	}
}

func TestHLSHandlerServesPlaylistAndAdvancesThrottleCursor(t *testing.T) {
	tm := newTranscodeManager(t.TempDir())
	defer tm.Close()

	sessDir := filepath.Join(tm.baseDir, "sess1")
	if err := os.MkdirAll(sessDir, 0o700); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(filepath.Join(sessDir, "index.m3u8"), []byte("#EXTM3U\n#EXTINF:2.0,\nseg_00003.ts\n"), 0o644); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(filepath.Join(sessDir, "seg_00003.ts"), []byte("tsdata"), 0o644); err != nil {
		t.Fatal(err)
	}

	sess := &transcodeSession{
		id:           "sess1",
		dir:          sessDir,
		done:         make(chan struct{}),
		cancel:       func() {},
		lastAccess:   time.Now(),
		throttleStop: make(chan struct{}),
	}
	close(sess.done)
	tm.mu.Lock()
	tm.sessions["sess1"] = sess
	tm.mu.Unlock()

	ms := &mediaServer{transcoder: tm}
	req := httptest.NewRequestWithContext(t.Context(), http.MethodGet, "/hls/sess1/seg_00003.ts", nil)
	req.SetPathValue("session", "sess1")
	req.SetPathValue("file", "seg_00003.ts")
	rec := httptest.NewRecorder()
	ms.handleHLSFile(rec, req)

	if rec.Code != http.StatusOK || rec.Body.String() != "tsdata" {
		t.Fatalf("HLS segment response = %d %q", rec.Code, rec.Body.String())
	}
	sess.mu.Lock()
	highest := sess.highestRequested
	sess.mu.Unlock()
	if highest != 3 {
		t.Fatalf("highestRequested = %d, want 3", highest)
	}

	tm.stopSession("sess1")
	if _, err := os.Stat(sessDir); !os.IsNotExist(err) {
		t.Fatalf("expected session shm dir to be removed on stop")
	}
}

func TestPlayerScriptIsServedForBrowsersWithoutNativeHLS(t *testing.T) {
	ms := &mediaServer{}
	req := httptest.NewRequestWithContext(t.Context(), http.MethodGet, "/player.js", nil)
	rec := httptest.NewRecorder()
	ms.handlePlayerScript(rec, req)

	if rec.Code != http.StatusOK {
		t.Fatalf("player.js status = %d", rec.Code)
	}
	if ct := rec.Header().Get("Content-Type"); !strings.Contains(ct, "javascript") {
		t.Fatalf("player.js content type = %q", ct)
	}
	body := rec.Body.Bytes()
	if !bytes.Contains(body, []byte("hls.js v")) || !bytes.Contains(body, []byte("Hls")) {
		t.Fatal("player.js is not the vendored hls.js bundle")
	}
	if !bytes.Contains(uiHTML, []byte(`src="/player.js"`)) {
		t.Fatal("the player page does not load the local HLS player")
	}
}

func TestThrottleDecisionPacesTheEncoderToRealTime(t *testing.T) {
	cases := []struct {
		name         string
		paused       bool
		client, wall int
		want         int
	}{
		{"player distance pauses", false, hlsMaxAheadSegments + 1, 0, throttlePause},
		{"live edge follower pauses on the wall clock", false, 0, hlsMaxAheadSegments + 1, throttlePause},
		{"inside both windows keeps running", false, hlsResumeAtAhead, hlsResumeAtAhead, throttleKeep},
		{"resumes when both distances fall", true, hlsResumeAtAhead, hlsResumeAtAhead, throttleResume},
		{"a stalled player keeps it paused", true, hlsMaxAheadSegments + 5, -50, throttleKeep},
	}
	for _, tc := range cases {
		t.Run(tc.name, func(t *testing.T) {
			if got := throttleDecision(tc.paused, tc.client, tc.wall); got != tc.want {
				t.Fatalf("throttleDecision(paused=%v, client=%d, wall=%d) = %d, want %d",
					tc.paused, tc.client, tc.wall, got, tc.want)
			}
		})
	}
}

func TestDirectPlayEligibleAcceptsThePreselectedAudioTrack(t *testing.T) {
	probe := ProbeResult{
		CanDirectPlay: true,
		AudioTracks:   []AudioTrack{{StreamIndex: 1, Codec: "aac", Channels: 2}},
	}
	cases := []struct {
		name       string
		audioIndex int
		subIndex   int
		startSec   float64
		want       bool
	}{
		{"no audio choice", -1, -1, 0, true},
		// The player preselects the first track, and the raw file plays exactly
		// that track: it must not force a transcode.
		{"preselected first track", 1, -1, 0, true},
		{"another audio track", 0, -1, 0, false},
		{"burned subtitles", 1, 0, 0, false},
		{"resuming mid-file", 1, -1, 120, false},
	}
	for _, tc := range cases {
		t.Run(tc.name, func(t *testing.T) {
			if got := directPlayEligible(probe, tc.audioIndex, tc.subIndex, tc.startSec); got != tc.want {
				t.Fatalf("directPlayEligible(audio=%d, sub=%d, start=%.0f) = %v, want %v",
					tc.audioIndex, tc.subIndex, tc.startSec, got, tc.want)
			}
		})
	}
	if directPlayEligible(ProbeResult{CanDirectPlay: false}, -1, -1, 0) {
		t.Fatal("a file the browser cannot play directly must be transcoded")
	}
}

func TestStartingASessionKeepsTheOtherViewerPlaying(t *testing.T) {
	tm := newTranscodeManager(t.TempDir())
	defer tm.Close()

	newFakeSession := func(id string, touched time.Time) *transcodeSession {
		dir := filepath.Join(tm.baseDir, id)
		if err := os.MkdirAll(dir, 0o700); err != nil {
			t.Fatal(err)
		}
		sess := &transcodeSession{
			id:           id,
			dir:          dir,
			done:         make(chan struct{}),
			cancel:       func() {},
			lastAccess:   touched,
			throttleStop: make(chan struct{}),
		}
		close(sess.done)
		return sess
	}

	first := newFakeSession("first", time.Now().Add(-time.Minute))
	second := newFakeSession("second", time.Now())
	tm.registerSession(first)
	tm.registerSession(second)

	// A second device (or a reloaded page) opening a stream must not stop the
	// stream another device is watching; only the least recently used session is
	// dropped once both transcode slots are taken.
	third := newFakeSession("third", time.Now().Add(time.Second))
	tm.registerSession(third)

	tm.mu.Lock()
	live := len(tm.sessions)
	_, hasFirst := tm.sessions["first"]
	_, hasSecond := tm.sessions["second"]
	_, hasThird := tm.sessions["third"]
	tm.mu.Unlock()

	if live != hlsMaxLiveSessions || hasFirst || !hasSecond || !hasThird {
		t.Fatalf("live sessions = %d (first=%v second=%v third=%v), want the idle session evicted",
			live, hasFirst, hasSecond, hasThird)
	}
	if _, err := os.Stat(first.dir); !os.IsNotExist(err) {
		t.Fatalf("evicted session directory still exists: %v", err)
	}
}

func TestPluginDefaultsDisabledStartsStopsAndAddsExtraFolders(t *testing.T) {
	setupMediaSandbox(t)
	extraDir := filepath.Join(t.TempDir(), "PickedShows")
	if err := os.MkdirAll(extraDir, 0o755); err != nil {
		t.Fatal(err)
	}
	if err := SaveServerConfig(ServerConfig{Port: 0, ExtraFolders: []string{}}); err != nil {
		t.Fatal(err)
	}

	type sentNotice struct {
		title   string
		body    string
		isError bool
	}
	var notices []sentNotice

	p := NewPlugin()
	p.localIPFn = func() string { return "192.0.2.42" }
	p.pickFolderFn = func(context.Context, string) (string, error) { return extraDir, nil }
	p.notifyFn = func(title, body string, isError bool) {
		notices = append(notices, sentNotice{title: title, body: body, isError: isError})
	}

	ctx, cancel := context.WithCancel(context.Background())
	defer cancel()
	done := make(chan struct{})
	updates := make(chan struct{}, 8)
	go func() {
		defer close(done)
		p.Run(ctx, func() { updates <- struct{}{} })
	}()

	p.mu.Lock()
	if p.enabled || p.server != nil {
		p.mu.Unlock()
		t.Fatal("plugin must start disabled with nil server")
	}
	p.mu.Unlock()

	items := p.MenuItems()
	if len(items) != 1 || !strings.Contains(items[0].Label, "Disabled") {
		t.Fatalf("unexpected initial menu items: %+v", items)
	}
	if len(items[0].Children) < 4 || !strings.Contains(items[0].Children[1].Label, "192.0.2.42") {
		t.Fatalf("expected toggle, local IP, and add folder actions, got %+v", items[0].Children)
	}

	p.HandleAction(ctx, actionAddFolder, "")
	cfg, err := LoadServerConfig()
	if err != nil || len(cfg.ExtraFolders) != 1 || cfg.ExtraFolders[0] != extraDir {
		t.Fatalf("expected extra folder persisted to config.json, got %+v (err=%v)", cfg, err)
	}

	p.HandleAction(ctx, actionToggle, "")
	p.mu.Lock()
	enabled := p.enabled
	srv := p.server
	p.mu.Unlock()
	if !enabled || srv == nil {
		t.Fatal("expected server to be running after toggle")
	}

	rootReq, err := http.NewRequestWithContext(t.Context(), http.MethodGet, fmt.Sprintf("http://127.0.0.1:%d/", srv.port), nil)
	if err != nil {
		t.Fatalf("build GET / request: %v", err)
	}
	resp, err := http.DefaultClient.Do(rootReq)
	if err != nil {
		t.Fatalf("GET /: %v", err)
	}
	pageBody, err := io.ReadAll(resp.Body)
	_ = resp.Body.Close()
	if err != nil {
		t.Fatalf("read /: %v", err)
	}
	if resp.StatusCode != http.StatusOK {
		t.Fatalf("GET / status = %d, want 200", resp.StatusCode)
	}
	if !bytes.Contains(pageBody, []byte(`src="/player.js"`)) {
		t.Fatal("the player page does not load /player.js")
	}

	// Chrome and Firefox cannot play the HLS playlist through <video src>, so the
	// page loads the vendored player from this server: it must be routable on the
	// same origin, without any network access.
	playerReq, err := http.NewRequestWithContext(t.Context(), http.MethodGet, fmt.Sprintf("http://127.0.0.1:%d/player.js", srv.port), nil)
	if err != nil {
		t.Fatalf("build GET /player.js request: %v", err)
	}
	playerResp, err := http.DefaultClient.Do(playerReq)
	if err != nil {
		t.Fatalf("GET /player.js: %v", err)
	}
	playerBody, err := io.ReadAll(playerResp.Body)
	_ = playerResp.Body.Close()
	if err != nil {
		t.Fatalf("read /player.js: %v", err)
	}
	if playerResp.StatusCode != http.StatusOK || !bytes.Contains(playerBody, []byte("hls.js v")) {
		t.Fatalf("GET /player.js = %d with %d bytes, want the hls.js bundle", playerResp.StatusCode, len(playerBody))
	}

	rootsReq, err := http.NewRequestWithContext(t.Context(), http.MethodGet, fmt.Sprintf("http://127.0.0.1:%d/api/roots", srv.port), nil)
	if err != nil {
		t.Fatalf("build GET /api/roots request: %v", err)
	}
	rootsResp, err := http.DefaultClient.Do(rootsReq)
	if err != nil {
		t.Fatalf("GET /api/roots: %v", err)
	}
	var payload struct {
		Roots []MediaRoot `json:"roots"`
	}
	if err := json.NewDecoder(rootsResp.Body).Decode(&payload); err != nil {
		_ = rootsResp.Body.Close()
		t.Fatal(err)
	}
	_ = rootsResp.Body.Close()
	if len(payload.Roots) != 1 || payload.Roots[0].Path != extraDir {
		t.Fatalf("unexpected /api/roots response: %+v", payload.Roots)
	}

	p.HandleAction(ctx, actionRemovePref+extraDir, "")
	cfgAfterRemove, err := LoadServerConfig()
	if err != nil || len(cfgAfterRemove.ExtraFolders) != 0 {
		t.Fatalf("expected extra folder removed, got %+v (err=%v)", cfgAfterRemove, err)
	}

	p.HandleAction(ctx, actionToggle, "")
	p.mu.Lock()
	if p.enabled || p.server != nil {
		p.mu.Unlock()
		t.Fatal("expected server to stop after second toggle")
	}
	p.mu.Unlock()

	for _, n := range notices {
		if n.isError {
			t.Fatalf("unexpected error notification during normal plugin flow: %+v", n)
		}
	}
	if len(notices) == 0 {
		t.Fatal("expected mocked notifications to be recorded")
	}

	cancel()
	select {
	case <-done:
	case <-time.After(2 * time.Second):
		t.Fatal("Plugin.Run did not exit on cancellation")
	}
}

func TestWatchAndDirURLRedirects(t *testing.T) {
	configHome, _ := setupMediaSandbox(t)
	rootDir := filepath.Join(t.TempDir(), "Series")
	showDir := filepath.Join(rootDir, "Example Series J")
	if err := os.MkdirAll(showDir, 0o755); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(filepath.Join(showDir, "S01E01.mkv"), []byte("video"), 0o644); err != nil {
		t.Fatal(err)
	}
	mymediaDir := filepath.Join(configHome, "mymedia")
	if err := os.MkdirAll(mymediaDir, 0o755); err != nil {
		t.Fatal(err)
	}
	markedJSON, _ := json.Marshal([]string{rootDir})
	if err := os.WriteFile(filepath.Join(mymediaDir, "marked_folders.json"), markedJSON, 0o644); err != nil {
		t.Fatal(err)
	}

	ms := &mediaServer{}
	check := func(method, target, rootVal, pathVal string, isWatch bool) *httptest.ResponseRecorder {
		req := httptest.NewRequestWithContext(t.Context(), method, target, nil)
		req.SetPathValue("root", rootVal)
		if pathVal != "" {
			req.SetPathValue("path", pathVal)
		}
		rec := httptest.NewRecorder()
		if isWatch {
			ms.handleWatchPage(rec, req)
		} else {
			ms.handleDirPage(rec, req)
		}
		return rec
	}

	rec := check(http.MethodGet, "/watch/0/Example%20Series%20J/S01E01.mkv", "0", "Example Series J/S01E01.mkv", true)
	if rec.Code != http.StatusOK {
		t.Fatalf("existing watch page status = %d, want 200", rec.Code)
	}

	rec = check(http.MethodGet, "/watch/0/Example%20Series%20J/deleted.mkv", "0", "Example Series J/deleted.mkv", true)
	if rec.Code != http.StatusFound || rec.Header().Get("Location") != "/dir/0/Example%20Series%20J" {
		t.Fatalf("missing file with existing parent = (%d, %q), want (302, /dir/0/Example%%20Series%%20J)",
			rec.Code, rec.Header().Get("Location"))
	}

	rec = check(http.MethodGet, "/watch/0/MissingShow/deleted.mkv", "0", "MissingShow/deleted.mkv", true)
	if rec.Code != http.StatusFound || rec.Header().Get("Location") != "/" {
		t.Fatalf("missing file and parent = (%d, %q), want (302, /)",
			rec.Code, rec.Header().Get("Location"))
	}

	rec = check(http.MethodGet, "/dir/0/Example%20Series%20J", "0", "Example Series J", false)
	if rec.Code != http.StatusOK {
		t.Fatalf("existing dir page status = %d, want 200", rec.Code)
	}

	rec = check(http.MethodGet, "/dir/0/MissingShow", "0", "MissingShow", false)
	if rec.Code != http.StatusFound || rec.Header().Get("Location") != "/" {
		t.Fatalf("missing dir = (%d, %q), want (302, /)", rec.Code, rec.Header().Get("Location"))
	}
}

func TestNotificationParamsLowPriorityAutoDisappear(t *testing.T) {
	urg, timeout := notificationParams(false)
	if urg != 0 || timeout <= 0 {
		t.Fatalf("notificationParams(false) = (%d, %v), want urgency 0 and positive timeout", urg, timeout)
	}
	errUrg, errTimeout := notificationParams(true)
	if errUrg != 2 || errTimeout != 0 {
		t.Fatalf("notificationParams(true) = (%d, %v), want urgency 2 and timeout 0", errUrg, errTimeout)
	}
}

func TestParseSeasonEpisodeRealPatterns(t *testing.T) {
	cases := []struct {
		path string
		want watchlist.EpisodeRef
	}{
		{"/series/Example Series D/Season 2/[ExampleGroup] Example Series D - S02E12 - Example Episode D.mkv", watchlist.EpisodeRef{Season: 2, Episode: 12}},
		{"/Downloads/Example Series K (Season 03)/Example Series K - S03E14v2.mkv", watchlist.EpisodeRef{Season: 3, Episode: 14}},
		{"/torrents/[ExampleGroup] Example Series B/01 - Example Series B/[ExampleGroup] Example Series B - 02v2 [A1B2C3D4].mkv", watchlist.EpisodeRef{Season: 1, Episode: 2}},
		{"/series/[ExampleGroup] Example Series I Complete Series/[ExampleGroup] Example Series I - 004.mkv", watchlist.EpisodeRef{Season: 1, Episode: 4}},
		{"/torrents/Example Series J/Example Series J Ep01.mp4", watchlist.EpisodeRef{Season: 1, Episode: 1}},
		{"/torrents/[ExampleGroup] Example Series L S1+S2+S3+OVAs+Movie/[ExampleGroup] Example Series L Season 03/[ExampleGroup] Example Series L Season 03 - 03.mkv", watchlist.EpisodeRef{Season: 3, Episode: 3}},
		{"/torrents/Example Series M/Season 1/S01E04-Example Episode [A1B2C3D4].mkv", watchlist.EpisodeRef{Season: 1, Episode: 4}},
		{"/Downloads/Example.Movie.2025.1080p.DS4K.mkv", watchlist.EpisodeRef{}},
	}
	for _, tc := range cases {
		got := watchlist.ParseSeasonEpisode(tc.path)
		if got != tc.want {
			t.Errorf("ParseSeasonEpisode(%q) = %+v, want %+v", tc.path, got, tc.want)
		}
	}
}

func TestWatchlistBrowseEnrichmentAndRecentItems(t *testing.T) {
	configHome, _ := setupMediaSandbox(t)
	rootDir := filepath.Join(t.TempDir(), "Series")
	seriesKDir := filepath.Join(rootDir, "Example Series K")
	s1Dir := filepath.Join(seriesKDir, "Season 1")
	s2Dir := filepath.Join(seriesKDir, "Season 2")
	oddTaxiDir := filepath.Join(rootDir, "Example Series J")
	for _, dir := range []string{s1Dir, s2Dir, oddTaxiDir} {
		if err := os.MkdirAll(dir, 0o755); err != nil {
			t.Fatal(err)
		}
	}
	for _, f := range []string{
		filepath.Join(s1Dir, "S01E01.mkv"),
		filepath.Join(s2Dir, "S02E01.mkv"),
		filepath.Join(s2Dir, "S02E02.mkv"),
		filepath.Join(s2Dir, "S02E03.mkv"),
		filepath.Join(oddTaxiDir, "Example Series J - 05.mkv"),
	} {
		if err := os.WriteFile(f, []byte("video"), 0o644); err != nil {
			t.Fatal(err)
		}
	}
	mymediaDir := filepath.Join(configHome, "mymedia")
	if err := os.MkdirAll(mymediaDir, 0o755); err != nil {
		t.Fatal(err)
	}
	markedJSON, _ := json.Marshal([]string{rootDir})
	if err := os.WriteFile(filepath.Join(mymediaDir, "marked_folders.json"), markedJSON, 0o644); err != nil {
		t.Fatal(err)
	}

	tNow := time.Date(2026, 11, 18, 12, 0, 0, 0, time.UTC)
	tEarlier := tNow.Add(-2 * time.Hour)
	posSeriesK := 543.2
	posOdd := 120.5
	s2e2Path := filepath.Join(s2Dir, "S02E02.mkv")
	oddPath := "/remote/host/Example Series J/Example Series J - 05.mkv"

	items := []watchlistapi.MediaItem{
		{
			Id:                  "test:series-k",
			Type:                watchlistapi.MediaItemTypeTv,
			Title:               "Example Series K",
			AddedAt:             tEarlier,
			LocalPath:           &seriesKDir,
			LastWatchedAt:       &tNow,
			LastWatchedPath:     &s2e2Path,
			LastWatchedPosition: &posSeriesK,
		},
		{
			Id:                  "tt14134550",
			Type:                watchlistapi.MediaItemTypeTv,
			Title:               "Example Series J",
			AddedAt:             tEarlier,
			LocalPath:           &oddTaxiDir,
			LastWatchedAt:       &tEarlier,
			LastWatchedPath:     &oddPath,
			LastWatchedPosition: &posOdd,
		},
	}

	watchlistSrv := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		if r.URL.Path != "/api/items" {
			http.NotFound(w, r)
			return
		}
		writeJSON(w, http.StatusOK, items)
	}))
	defer watchlistSrv.Close()

	ms := &mediaServer{
		watchlist:  newWatchlistClient(watchlistSrv.URL, watchlistSrv.Client()),
		frameCache: make(map[string]cachedFrame),
		frameSem:   make(chan struct{}, 2),
	}

	// 1. Browse Season 2: S02E01=seen, S02E02=current+resume, S02E03=unseen.
	req := httptest.NewRequestWithContext(t.Context(), http.MethodGet, "/api/browse?root=0&path=Example+Series+K/Season+2", nil)
	rec := httptest.NewRecorder()
	ms.handleBrowse(rec, req)
	if rec.Code != http.StatusOK {
		t.Fatalf("handleBrowse status = %d", rec.Code)
	}
	var browseResp BrowseResponse
	if err := json.NewDecoder(rec.Body).Decode(&browseResp); err != nil {
		t.Fatal(err)
	}
	if len(browseResp.Entries) != 3 {
		t.Fatalf("got %d entries, want 3", len(browseResp.Entries))
	}
	if browseResp.Entries[0].WatchState != watchStateSeen {
		t.Errorf("S02E01 WatchState = %q, want %q", browseResp.Entries[0].WatchState, watchStateSeen)
	}
	if browseResp.Entries[1].WatchState != watchStateCurrent || browseResp.Entries[1].ResumePosition != posSeriesK {
		t.Errorf("S02E02 = (%q, %v), want (%q, %v)", browseResp.Entries[1].WatchState, browseResp.Entries[1].ResumePosition, watchStateCurrent, posSeriesK)
	}
	if browseResp.Entries[2].WatchState != "" {
		t.Errorf("S02E03 WatchState = %q, want empty", browseResp.Entries[2].WatchState)
	}

	// 2. Browse show directory: Season 1=seen, Season 2=current.
	dirReq := httptest.NewRequestWithContext(t.Context(), http.MethodGet, "/api/browse?root=0&path=Example+Series+K", nil)
	dirRec := httptest.NewRecorder()
	ms.handleBrowse(dirRec, dirReq)
	var dirResp BrowseResponse
	if err := json.NewDecoder(dirRec.Body).Decode(&dirResp); err != nil {
		t.Fatal(err)
	}
	if dirResp.Entries[0].WatchState != watchStateSeen || dirResp.Entries[1].WatchState != watchStateCurrent {
		t.Fatalf("season dirs = (%+v, %+v), want Season 1 seen and Season 2 current", dirResp.Entries[0], dirResp.Entries[1])
	}

	// 3. Recent items: ordered newest first, remote Example Series J relocated locally.
	recReq := httptest.NewRequestWithContext(t.Context(), http.MethodGet, "/api/watchlist/recent", nil)
	recResp := httptest.NewRecorder()
	ms.handleWatchlistRecent(recResp, recReq)
	if recResp.Code != http.StatusOK {
		t.Fatalf("recent status = %d", recResp.Code)
	}
	var recent RecentWatchResponse
	if err := json.NewDecoder(recResp.Body).Decode(&recent); err != nil {
		t.Fatal(err)
	}
	if !recent.Available || len(recent.Items) != 2 {
		t.Fatalf("unexpected recent response: %+v", recent)
	}
	if recent.Items[0].Title != "Example Series K" || recent.Items[0].EpisodeText != "S02E02" || !recent.Items[0].Playable || recent.Items[0].FrameURL == "" {
		t.Errorf("recent[0] = %+v", recent.Items[0])
	}
	if recent.Items[1].Title != "Example Series J" || recent.Items[1].EpisodeText != "S01E05" || !recent.Items[1].Playable || recent.Items[1].RelPath != "Example Series J/Example Series J - 05.mkv" {
		t.Errorf("recent[1] = %+v", recent.Items[1])
	}

	// 4. Frame handler rejects traversal and cleans cache on stop.
	badFrameReq := httptest.NewRequestWithContext(t.Context(), http.MethodGet, "/api/frame?root=0&path=../secret.mkv", nil)
	badFrameRec := httptest.NewRecorder()
	ms.handleFrame(badFrameRec, badFrameReq)
	if badFrameRec.Code != http.StatusNotFound {
		t.Errorf("traversal /api/frame status = %d, want 404", badFrameRec.Code)
	}
	ms.stop()
	ms.frameMu.Lock()
	if ms.frameCache != nil {
		t.Error("expected frameCache cleared on stop")
	}
	ms.frameMu.Unlock()
}
