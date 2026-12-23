// ffprobe inspection and audio/subtitle transcoding helpers.

package mediaserver

import (
	"context"
	"crypto/rand"
	"encoding/hex"
	"encoding/json"
	"errors"
	"fmt"
	"log/slog"
	"os"
	"os/exec"
	"path/filepath"
	"strconv"
	"strings"
	"sync"
	"time"

	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray"
)

const (
	hlsSegmentSeconds   = 2
	hlsRollingListSize  = 60 // 2 minutes of rolling 2s segments in RAM (/dev/shm)
	hlsMaxAheadSegments = 20 // Pause ffmpeg when 40s ahead of the player or of real time
	hlsResumeAtAhead    = 10
	hlsSessionIdleTTL   = 2 * time.Minute
	hlsReapInterval     = 10 * time.Second
	// One transcode per watching device. Opening the media server on a second
	// device used to stop the first device's stream, which its player reports as
	// an unsupported format mid-playback.
	hlsMaxLiveSessions  = 2
	hlsReadyWaitTimeout = 20 * time.Second
	hlsWorkDirName      = "mytoolbox-media-server"
	vaapiDevicePath     = "/dev/dri/renderD128"

	// ffmpeg defaults to one thread per core for decoding, filtering and
	// libx264, and every one of those threads keeps its own frame buffers. Left
	// alone, a single playback pins every core and reserves hundreds of MB while
	// the rest of the desktop waits. These caps keep the resident set predictable
	// and leave cores for foreground work; HLS only needs a little more than
	// realtime from the encoder.
	ffmpegThreads       = 4
	ffmpegFilterThreads = 1
)

type AudioTrack struct {
	StreamIndex int    `json:"stream_index"`
	Codec       string `json:"codec"`
	Language    string `json:"language,omitempty"`
	Title       string `json:"title,omitempty"`
	Channels    int    `json:"channels,omitempty"`
}

type SubtitleTrack struct {
	StreamIndex int    `json:"stream_index"`
	SubIndex    int    `json:"sub_index"`
	Codec       string `json:"codec"`
	Language    string `json:"language,omitempty"`
	Title       string `json:"title,omitempty"`
}

type ProbeResult struct {
	Duration       float64         `json:"duration"`
	VideoCodec     string          `json:"video_codec"`
	PixFmt         string          `json:"pix_fmt"`
	Width          int             `json:"width"`
	Height         int             `json:"height"`
	CanDirectPlay  bool            `json:"can_direct_play"`
	CanCopyVideo   bool            `json:"can_copy_video"`
	AudioTracks    []AudioTrack    `json:"audio_tracks"`
	SubtitleTracks []SubtitleTrack `json:"subtitle_tracks"`
	WatchState     string          `json:"watch_state,omitempty"`
	ResumePosition float64         `json:"resume_position,omitempty"`
}

type ffprobeOutput struct {
	Format struct {
		Duration string `json:"duration"`
	} `json:"format"`
	Streams []struct {
		Index     int               `json:"index"`
		CodecType string            `json:"codec_type"`
		CodecName string            `json:"codec_name"`
		PixFmt    string            `json:"pix_fmt"`
		Width     int               `json:"width"`
		Height    int               `json:"height"`
		Channels  int               `json:"channels"`
		Tags      map[string]string `json:"tags"`
	} `json:"streams"`
}

func probeMediaFile(ctx context.Context, filePath string) (ProbeResult, error) {
	if _, err := exec.LookPath("ffprobe"); err != nil {
		return ProbeResult{}, errors.New("ffprobe is not installed")
	}
	cmd := exec.CommandContext(ctx, "ffprobe",
		"-v", "quiet",
		"-print_format", "json",
		"-show_format",
		"-show_streams",
		filePath,
	)
	out, err := cmd.Output()
	if err != nil {
		return ProbeResult{}, fmt.Errorf("ffprobe failed: %w", err)
	}
	return parseProbeOutput(filePath, out)
}

func parseProbeOutput(filePath string, rawJSON []byte) (ProbeResult, error) {
	var raw ffprobeOutput
	if err := json.Unmarshal(rawJSON, &raw); err != nil {
		return ProbeResult{}, fmt.Errorf("decode ffprobe output: %w", err)
	}
	var res ProbeResult
	if d, err := strconv.ParseFloat(strings.TrimSpace(raw.Format.Duration), 64); err == nil && d > 0 {
		res.Duration = d
	}
	res.AudioTracks = make([]AudioTrack, 0)
	res.SubtitleTracks = make([]SubtitleTrack, 0)

	subOrdinal := 0
	for _, s := range raw.Streams {
		switch s.CodecType {
		case "video":
			if res.VideoCodec == "" && s.CodecName != "mjpeg" && s.CodecName != "png" {
				res.VideoCodec = strings.ToLower(s.CodecName)
				res.PixFmt = strings.ToLower(s.PixFmt)
				res.Width = s.Width
				res.Height = s.Height
			}
		case "audio":
			res.AudioTracks = append(res.AudioTracks, AudioTrack{
				StreamIndex: s.Index,
				Codec:       strings.ToLower(s.CodecName),
				Language:    streamTag(s.Tags, "language"),
				Title:       streamTag(s.Tags, "title"),
				Channels:    s.Channels,
			})
		case "subtitle":
			res.SubtitleTracks = append(res.SubtitleTracks, SubtitleTrack{
				StreamIndex: s.Index,
				SubIndex:    subOrdinal,
				Codec:       strings.ToLower(s.CodecName),
				Language:    streamTag(s.Tags, "language"),
				Title:       streamTag(s.Tags, "title"),
			})
			subOrdinal++
		}
	}

	ext := strings.ToLower(filepath.Ext(filePath))
	res.CanCopyVideo = isIOS10SafeH264(res.VideoCodec, res.PixFmt)
	res.CanDirectPlay = res.CanCopyVideo &&
		(ext == ".mp4" || ext == ".m4v" || ext == ".mov") &&
		allAudioIOS10DirectSafe(res.AudioTracks)
	return res, nil
}

func streamTag(tags map[string]string, key string) string {
	for k, v := range tags {
		if strings.EqualFold(k, key) {
			return strings.TrimSpace(v)
		}
	}
	return ""
}

func isIOS10SafeH264(codec, pixFmt string) bool {
	if codec != "h264" {
		return false
	}
	return pixFmt == "" || pixFmt == "yuv420p" || pixFmt == "yuvj420p"
}

// allAudioIOS10DirectSafe requires every track to be playable as-is. One
// decodable track is not enough: which track a browser picks is up to it, and a
// file whose second track is EAC3 leaves that browser an audio stream it cannot
// decode. A file that fails this is transcoded, which normalizes the audio.
func allAudioIOS10DirectSafe(tracks []AudioTrack) bool {
	for _, t := range tracks {
		if (t.Codec != "aac" && t.Codec != "mp3") || t.Channels > 2 {
			return false
		}
	}
	return true
}

func escapeFFmpegFilterPath(p string) string {
	var b strings.Builder
	b.Grow(len(p) + 16)
	for _, r := range p {
		switch r {
		case '\\', '\'', ':', ',', ';', '[', ']':
			b.WriteByte('\\')
			b.WriteRune(r)
		default:
			b.WriteRune(r)
		}
	}
	return b.String()
}

type transcodeRequest struct {
	FilePath   string
	Probe      ProbeResult
	StartSec   float64
	AudioIndex int
	SubIndex   int
	Quality    string
	UseVAAPI   bool
}

func buildFFmpegHLSArgs(req transcodeRequest, sessionDir string, inputFile string) []string {
	var args []string
	burnSub := req.SubIndex >= 0
	targetHeight := 720
	maxRate := "2500k"
	bufSize := "5000k"
	if req.Quality == "1080" {
		targetHeight = 1080
		maxRate = "4500k"
		bufSize = "9000k"
	}

	needsScale := req.Probe.Height > targetHeight
	canCopyVideo := req.Probe.CanCopyVideo && !burnSub && !needsScale

	if !canCopyVideo && req.UseVAAPI {
		args = append(args, "-init_hw_device", "vaapi=va:"+vaapiDevicePath, "-filter_hw_device", "va")
	}

	if req.StartSec > 0 {
		args = append(args, "-ss", strconv.FormatFloat(req.StartSec, 'f', 2, 64))
		if burnSub {
			args = append(args, "-copyts")
		}
	}
	args = append(args, "-threads", strconv.Itoa(ffmpegThreads), "-i", inputFile, "-map", "0:v:0")

	if req.AudioIndex >= 0 {
		args = append(args, "-map", fmt.Sprintf("0:%d", req.AudioIndex))
	} else if len(req.Probe.AudioTracks) > 0 {
		args = append(args, "-map", "0:a:0")
	}

	if canCopyVideo {
		args = append(args, "-c:v", "copy")
	} else {
		var vfParts []string
		vfParts = append(vfParts, fmt.Sprintf("scale=-2:'min(%d,ih)'", targetHeight))
		if burnSub {
			vfParts = append(vfParts, fmt.Sprintf("subtitles=filename='%s':si=%d",
				escapeFFmpegFilterPath(inputFile), req.SubIndex))
		}
		if req.StartSec > 0 && burnSub {
			vfParts = append(vfParts, "setpts=PTS-STARTPTS")
			args = append(args, "-af", "asetpts=PTS-STARTPTS")
		}
		if req.UseVAAPI {
			vfParts = append(vfParts, "format=nv12", "hwupload")
			args = append(args,
				"-filter_threads", strconv.Itoa(ffmpegFilterThreads),
				"-vf", strings.Join(vfParts, ","),
				"-c:v", "h264_vaapi",
				"-profile:v", "main",
				"-qp", "23",
				"-g", "48",
			)
		} else {
			// zerolatency drops the lookahead/B-frame machinery, which is the
			// CPU and memory headroom a live HLS encode does not get value from.
			args = append(args,
				"-filter_threads", strconv.Itoa(ffmpegFilterThreads),
				"-vf", strings.Join(vfParts, ","),
				"-c:v", "libx264",
				"-preset", "superfast",
				"-tune", "zerolatency",
				"-crf", "24",
				"-maxrate", maxRate,
				"-bufsize", bufSize,
				"-pix_fmt", "yuv420p",
				"-profile:v", "main",
				"-level", "4.0",
				"-g", "48",
				"-sc_threshold", "0",
				"-threads", strconv.Itoa(ffmpegThreads),
			)
		}
	}

	if len(req.Probe.AudioTracks) > 0 {
		args = append(args, "-c:a", "aac", "-ac", "2", "-b:a", "160k")
	}

	args = append(args,
		"-sn",
		"-f", "hls",
		"-hls_time", strconv.Itoa(hlsSegmentSeconds),
		"-hls_list_size", strconv.Itoa(hlsRollingListSize),
		"-hls_flags", "delete_segments+temp_file",
		"-hls_segment_filename", filepath.Join(sessionDir, "seg_%05d.ts"),
		filepath.Join(sessionDir, "index.m3u8"),
	)
	return args
}

// directPlayEligible reports whether the file can be sent to the browser as-is.
// The player always sends the chosen audio stream, and its default choice is the
// first track, which is exactly what serving the raw file plays anyway: treating
// that default as an explicit selection would transcode every compatible file.
// Any other track, burned subtitles or a seek need the transcoder.
func directPlayEligible(probe ProbeResult, audioIndex, subIndex int, startSec float64) bool {
	if !probe.CanDirectPlay || subIndex >= 0 || startSec != 0 {
		return false
	}
	if audioIndex < 0 || len(probe.AudioTracks) == 0 {
		return true
	}
	return audioIndex == probe.AudioTracks[0].StreamIndex
}

func detectVAAPISupport() bool {
	if _, err := os.Stat(vaapiDevicePath); err != nil {
		return false
	}
	if _, err := exec.LookPath("ffmpeg"); err != nil {
		return false
	}
	ctx, cancel := context.WithTimeout(context.Background(), 3*time.Second)
	defer cancel()
	cmd := exec.CommandContext(ctx, "ffmpeg",
		"-v", "error",
		"-init_hw_device", "vaapi=va:"+vaapiDevicePath,
		"-f", "lavfi",
		"-i", "color=c=black:s=128x128:d=0.1",
		"-vf", "format=nv12,hwupload",
		"-c:v", "h264_vaapi",
		"-f", "null",
		"-",
	)
	return cmd.Run() == nil
}

func shmBaseDir() string {
	return filepath.Join("/dev/shm", hlsWorkDirName)
}

type transcodeSession struct {
	id               string
	dir              string
	cmd              *exec.Cmd
	cancel           context.CancelFunc
	done             chan struct{}
	stderr           *omnitray.TailBuffer
	mu               sync.Mutex
	paused           bool
	stopped          bool
	highestRequested int
	lastAccess       time.Time
	startedAt        time.Time
	throttleStop     chan struct{}
}

type transcodeManager struct {
	baseDir    string
	requireRAM bool
	useVAAPI   bool
	mu         sync.Mutex
	sessions   map[string]*transcodeSession
	stopCh     chan struct{}
	stopOnce   sync.Once
	wg         sync.WaitGroup
}

func newTranscodeManager(baseDir string) *transcodeManager {
	requireRAM := baseDir == ""
	if requireRAM {
		baseDir = shmBaseDir()
	}
	useVAAPI := detectVAAPISupport()
	if useVAAPI {
		slog.Info("mediaserver: VAAPI hardware H.264 encoding enabled")
	}
	tm := &transcodeManager{
		baseDir:    baseDir,
		requireRAM: requireRAM,
		useVAAPI:   useVAAPI,
		sessions:   make(map[string]*transcodeSession),
		stopCh:     make(chan struct{}),
	}
	tm.wg.Add(1)
	go tm.reapLoop()
	return tm
}

func (tm *transcodeManager) Close() {
	tm.stopOnce.Do(func() { close(tm.stopCh) })
	tm.wg.Wait()

	tm.mu.Lock()
	all := make([]*transcodeSession, 0, len(tm.sessions))
	for _, s := range tm.sessions {
		all = append(all, s)
	}
	tm.sessions = map[string]*transcodeSession{}
	tm.mu.Unlock()

	for _, s := range all {
		s.stop()
	}
	_ = os.RemoveAll(tm.baseDir)
}

func (tm *transcodeManager) startSession(req transcodeRequest) (*transcodeSession, error) {
	if _, err := exec.LookPath("ffmpeg"); err != nil {
		return nil, errors.New("ffmpeg is not installed")
	}
	if tm.requireRAM {
		if err := verifyHLSRAMFilesystem(filepath.Dir(tm.baseDir)); err != nil {
			return nil, err
		}
	}
	id, err := randomSessionID()
	if err != nil {
		return nil, err
	}
	dir := filepath.Join(tm.baseDir, id)
	if err := os.MkdirAll(dir, 0o700); err != nil {
		return nil, fmt.Errorf("create shm session dir: %w", err)
	}
	if tm.requireRAM {
		if err := verifyHLSRAMFilesystem(dir); err != nil {
			_ = os.RemoveAll(dir)
			return nil, err
		}
	}
	slog.Debug("mediaserver: HLS session storage", "session", id, "directory", dir, "require_ram", tm.requireRAM)

	inputLinkName := "input" + filepath.Ext(req.FilePath)
	inputLinkPath := filepath.Join(dir, inputLinkName)
	if err := os.Symlink(req.FilePath, inputLinkPath); err != nil {
		inputLinkPath = req.FilePath
	}

	ctx, cancel := context.WithCancel(context.Background())
	args := buildFFmpegHLSArgs(req, dir, inputLinkPath)
	cmd := exec.CommandContext(ctx, "ffmpeg", args...)
	cmd.Dir = dir
	stderrBuf := omnitray.NewTailBuffer(2048)
	cmd.Stderr = stderrBuf
	if err := cmd.Start(); err != nil {
		cancel()
		_ = os.RemoveAll(dir)
		return nil, fmt.Errorf("start ffmpeg: %w", err)
	}
	lowerProcessPriority(cmd)

	sess := &transcodeSession{
		id:           id,
		dir:          dir,
		cmd:          cmd,
		cancel:       cancel,
		done:         make(chan struct{}),
		stderr:       stderrBuf,
		lastAccess:   time.Now(),
		startedAt:    time.Now(),
		throttleStop: make(chan struct{}),
	}

	go func() {
		defer close(sess.done)
		if err := cmd.Wait(); err != nil && ctx.Err() == nil {
			slog.Warn("mediaserver: ffmpeg exited with error", "session", id, "error", err)
		}
	}()

	tm.wg.Add(1)
	go func() {
		defer tm.wg.Done()
		tm.throttleLoop(sess)
	}()

	tm.registerSession(sess)
	return sess, nil
}

func (tm *transcodeManager) getSession(id string) *transcodeSession {
	tm.mu.Lock()
	defer tm.mu.Unlock()
	sess := tm.sessions[id]
	if sess != nil {
		sess.touch()
	}
	return sess
}

func (tm *transcodeManager) stopSession(id string) {
	tm.mu.Lock()
	sess := tm.sessions[id]
	if sess != nil {
		delete(tm.sessions, id)
	}
	tm.mu.Unlock()
	if sess != nil {
		sess.stop()
	}
}

func (tm *transcodeManager) registerSession(sess *transcodeSession) {
	tm.mu.Lock()
	tm.sessions[sess.id] = sess
	victims := tm.evictOldestSessionsLocked(hlsMaxLiveSessions)
	tm.mu.Unlock()
	for _, victim := range victims {
		victim.stop()
	}
}

// evictOldestSessionsLocked drops the least recently watched sessions until at
// most keep remain and returns them for the caller to stop outside the lock.
func (tm *transcodeManager) evictOldestSessionsLocked(keep int) []*transcodeSession {
	var victims []*transcodeSession
	for len(tm.sessions) > keep {
		var oldestID string
		var oldest *transcodeSession
		for id, sess := range tm.sessions {
			if oldest == nil || sess.lastAccessed().Before(oldest.lastAccessed()) {
				oldestID, oldest = id, sess
			}
		}
		if oldest == nil {
			break
		}
		delete(tm.sessions, oldestID)
		victims = append(victims, oldest)
	}
	return victims
}

func (tm *transcodeManager) reapLoop() {
	defer tm.wg.Done()
	ticker := time.NewTicker(hlsReapInterval)
	defer ticker.Stop()
	for {
		select {
		case <-tm.stopCh:
			return
		case <-ticker.C:
			tm.reapIdle()
		}
	}
}

func (tm *transcodeManager) reapIdle() {
	now := time.Now()
	var expired []*transcodeSession
	tm.mu.Lock()
	for id, sess := range tm.sessions {
		if now.Sub(sess.lastAccessed()) > hlsSessionIdleTTL {
			delete(tm.sessions, id)
			expired = append(expired, sess)
		}
	}
	tm.mu.Unlock()
	for _, sess := range expired {
		sess.stop()
	}
}

func (tm *transcodeManager) throttleLoop(sess *transcodeSession) {
	// The throttle only needs to react within a couple of seconds; scanning the
	// segment directory every second instead of twice a second halves the
	// syscall churn during playback.
	ticker := time.NewTicker(time.Second)
	defer ticker.Stop()
	for {
		select {
		case <-sess.done:
			return
		case <-sess.throttleStop:
			return
		case <-tm.stopCh:
			return
		case <-ticker.C:
			sess.evaluateThrottle()
		}
	}
}

func (sess *transcodeSession) evaluateThrottle() {
	latestSeg := highestSegmentInDir(sess.dir)
	sess.mu.Lock()
	defer sess.mu.Unlock()
	if sess.stopped || latestSeg < 0 {
		return
	}
	clientAhead := latestSeg - sess.highestRequested
	wallAhead := latestSeg - int(time.Since(sess.startedAt)/(time.Duration(hlsSegmentSeconds)*time.Second))
	switch throttleDecision(sess.paused, clientAhead, wallAhead) {
	case throttlePause:
		if pauseProcess(sess.cmd) {
			sess.paused = true
		}
	case throttleResume:
		if resumeProcess(sess.cmd) {
			sess.paused = false
		}
	}
}

const (
	throttleKeep = iota
	throttlePause
	throttleResume
)

// throttleDecision reports what a running transcode should do given how far the
// produced segments run ahead of the player (clientAhead) and of real elapsed
// playback time (wallAhead), both in segments.
//
// The client distance alone is not enough: a player that follows the live edge
// (hls.js, and native players that chase a sliding window) requests the newest
// segment, so clientAhead stays near zero while the encoder races through the
// file. The playlist then slides past the position being played and the player's
// next fragment is already deleted. The wall clock caps that; a player that stops
// asking keeps the client distance high, so a pause still freezes the encoder.
func throttleDecision(paused bool, clientAhead, wallAhead int) int {
	ahead := clientAhead
	if wallAhead > ahead {
		ahead = wallAhead
	}
	if !paused && ahead > hlsMaxAheadSegments {
		return throttlePause
	}
	if paused && clientAhead <= hlsResumeAtAhead && wallAhead <= hlsResumeAtAhead {
		return throttleResume
	}
	return throttleKeep
}

func (sess *transcodeSession) noteSegmentRequested(name string) {
	num, ok := parseSegmentNumber(name)
	if !ok {
		return
	}
	sess.mu.Lock()
	if num > sess.highestRequested {
		sess.highestRequested = num
	}
	sess.lastAccess = time.Now()
	sess.mu.Unlock()

	// Resume only when the buffered lead reaches the low-water mark.
	sess.evaluateThrottle()
}

func (sess *transcodeSession) touch() {
	sess.mu.Lock()
	sess.lastAccess = time.Now()
	sess.mu.Unlock()
}

func (sess *transcodeSession) lastAccessed() time.Time {
	sess.mu.Lock()
	defer sess.mu.Unlock()
	return sess.lastAccess
}

func (sess *transcodeSession) stop() {
	sess.mu.Lock()
	if sess.stopped {
		sess.mu.Unlock()
		return
	}
	sess.stopped = true
	wasPaused := sess.paused
	sess.paused = false
	close(sess.throttleStop)
	sess.mu.Unlock()

	if wasPaused {
		resumeProcess(sess.cmd)
	}
	sess.cancel()
	<-sess.done
	_ = os.RemoveAll(sess.dir)
}

func (sess *transcodeSession) waitReady(ctx context.Context) error {
	deadline := time.Now().Add(hlsReadyWaitTimeout)
	m3u8Path := filepath.Join(sess.dir, "index.m3u8")
	for time.Now().Before(deadline) {
		if data, err := os.ReadFile(m3u8Path); err == nil {
			content := string(data)
			if strings.Count(content, ".ts") >= 2 || (strings.Contains(content, "#EXT-X-ENDLIST") && strings.Contains(content, ".ts")) {
				return nil
			}
		}
		select {
		case <-ctx.Done():
			return ctx.Err()
		case <-sess.done:
			if data, err := os.ReadFile(m3u8Path); err == nil && strings.Contains(string(data), ".ts") {
				return nil
			}
			detail := ""
			if sess.stderr != nil {
				detail = strings.TrimSpace(sess.stderr.String())
			}
			if detail != "" {
				return fmt.Errorf("transcoder failed: %s", detail)
			}
			return errors.New("transcoder exited before producing HLS segments")
		case <-time.After(100 * time.Millisecond):
		}
	}
	return errors.New("timed out waiting for HLS playlist")
}

func highestSegmentInDir(dir string) int {
	entries, err := os.ReadDir(dir)
	if err != nil {
		return -1
	}
	highest := -1
	for _, entry := range entries {
		if entry.IsDir() {
			continue
		}
		if num, ok := parseSegmentNumber(entry.Name()); ok && num > highest {
			highest = num
		}
	}
	return highest
}

func parseSegmentNumber(name string) (int, bool) {
	if !strings.HasPrefix(name, "seg_") || !strings.HasSuffix(name, ".ts") {
		return 0, false
	}
	raw := strings.TrimSuffix(strings.TrimPrefix(name, "seg_"), ".ts")
	num, err := strconv.Atoi(raw)
	if err != nil || num < 0 {
		return 0, false
	}
	return num, true
}

func randomSessionID() (string, error) {
	var b [12]byte
	if _, err := rand.Read(b[:]); err != nil {
		return "", err
	}
	return hex.EncodeToString(b[:]), nil
}
