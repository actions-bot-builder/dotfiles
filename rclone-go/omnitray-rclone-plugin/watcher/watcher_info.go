// Parses rclone lsjson listings and file info.

package watcher

import (
	"bufio"
	"context"
	"encoding/json"
	"fmt"
	"log/slog"
	"strings"
	"sync"
	"time"

	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/config"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/types"
	"github.com/samber/lo"
)

// latestLsjsonLimit is the number of newest entries kept from a listing.
const latestLsjsonLimit = 30

func (w *Watcher) fetchAboutInfo(remoteCfg *config.RcloneRemoteConfig, aboutDoneCh chan aboutDone) {
	localPath := remoteCfg.LocalPath
	rootRemote := config.GetRootRemote(remoteCfg.RemotePath)
	configPath := w.rcloneConfigPath(localPath)
	rcloneExe := w.rcloneExecutable
	remotePath := remoteCfg.RemotePath

	go func() {
		ctx, cancel := context.WithTimeout(context.Background(), 15*time.Second)
		defer cancel()

		out, _, err := w.commander.RunRclone(ctx, rcloneExe,
			[]string{rcloneFlagConfig, configPath, rcloneCmdAbout, remotePath, "--json"},
			ExecutionOptions{MaxOutputBuffer: MaxOutputBuffer})

		var data *aboutResponse
		if err == nil && len(out) > 0 {
			var parsed aboutResponse
			if unmarshalErr := json.Unmarshal([]byte(out), &parsed); unmarshalErr != nil {
				slog.Warn("Failed to decode rclone about JSON", "path", localPath, "error", unmarshalErr)
			} else {
				data = &parsed
			}
		}

		aboutDoneCh <- aboutDone{localPath: localPath, rootRemote: rootRemote, data: data}
	}()
}

func aboutValueOrMissing(v *int64) int64 {
	if v == nil || *v < 0 {
		return -1
	}
	return *v
}

func (w *Watcher) onAboutFinished(result aboutDone, syncDoneCh chan syncDone, aboutDoneCh chan aboutDone, lsjsonDoneCh chan lsjsonDone) {
	if result.data != nil {
		w.mu.Lock()
		rs := w.state.getRemoteState(result.localPath)
		old := rs.AboutInfo
		if old == nil {
			old = &aboutCacheEntry{}
		}

		free := aboutValueOrMissing(result.data.Free)
		total := aboutValueOrMissing(result.data.Total)
		used := aboutValueOrMissing(result.data.Used)

		if free == -1 {
			free = old.Free
		}
		if total == -1 {
			total = old.Total
		}
		if used == -1 {
			used = old.Used
		}

		warningSent := old.WarningSent
		if total > 0 && used >= 0 {
			pct := float64(used) / float64(total) * 100
			if pct >= 90 && !warningSent {
				pathName := config.GetDisplayName(result.localPath)
				w.notifier.Notify("Cloud Storage Alert", fmt.Sprintf("Storage usage for %s is at %.1f%%.", pathName, pct), 1)
				warningSent = true
			} else if pct < 85 {
				warningSent = false
			}
		}

		entry := &aboutCacheEntry{Free: free, Total: total, Used: used, WarningSent: warningSent}
		rs.AboutInfo = entry
		w.mu.Unlock()
		w.lsjsonCache.SaveAbout(result.localPath, entry)
	}
	w.emitStatusUpdate()
	w.processNextCommand(result.rootRemote, syncDoneCh, aboutDoneCh, lsjsonDoneCh)
}

func (w *Watcher) fetchLsjsonInfo(remoteCfg *config.RcloneRemoteConfig, lsjsonDoneCh chan lsjsonDone) {
	localPath := remoteCfg.LocalPath
	rootRemote := config.GetRootRemote(remoteCfg.RemotePath)
	rcloneExe := w.rcloneExecutable
	args := w.lsjsonArgs(remoteCfg)

	go func() {
		ctx, cancel := context.WithTimeout(context.Background(), 60*time.Second)
		defer cancel()

		// rclone streams the JSON array with one entry per line. Decode each
		// line as it arrives so huge listings are never truncated by the
		// bounded output buffer and the newest entries always survive.
		var mu sync.Mutex
		var files []types.FileChange
		handleLine := func(line string) {
			entry, ok := parseLsjsonLine(line)
			if !ok {
				return
			}
			mu.Lock()
			insertLatestFile(&files, newLsjsonFile(entry), latestLsjsonLimit)
			mu.Unlock()
		}

		out, exitCode, err := w.commander.RunRclone(ctx, rcloneExe, args, ExecutionOptions{
			MaxOutputBuffer: MaxOutputBuffer * 4,
			OnOutputLine:    handleLine,
		})

		ok := err == nil && exitCode == 0
		mu.Lock()
		if !ok {
			files = nil
		} else if len(files) == 0 && len(out) > 0 {
			// Commanders without line streaming only return buffered output.
			files = decodeLatestLsjsonFiles(out, latestLsjsonLimit)
		}
		resultFiles := files
		mu.Unlock()

		lsjsonDoneCh <- lsjsonDone{localPath: localPath, rootRemote: rootRemote, files: resultFiles, ok: ok}
	}()
}

type lsjsonEntry struct {
	Path    string  `json:"Path"`
	ModTime *string `json:"ModTime"`
}

func decodeLatestLsjsonFiles(out string, limit int) []types.FileChange {
	if limit <= 0 {
		return nil
	}

	// rclone streams the JSON array; in practice each entry arrives on its own
	// line. Decode the array directly when possible, then fall back to a
	// line-oriented scan so interleaved stderr/log lines do not discard the
	// whole snapshot.
	if files := decodeLsjsonArray(out, limit); files != nil {
		return files
	}
	return decodeLsjsonLines(out, limit)
}

func decodeLsjsonArray(out string, limit int) []types.FileChange {
	dec := json.NewDecoder(strings.NewReader(out))
	tok, err := dec.Token()
	if err != nil {
		return nil
	}
	if delim, ok := tok.(json.Delim); !ok || delim != '[' {
		return nil
	}

	// The tray only displays the newest few entries, so keep a bounded sorted
	// window instead of decoding and sorting every file from large remotes.
	files := make([]types.FileChange, 0, limit)
	for dec.More() {
		var entry lsjsonEntry
		if err := dec.Decode(&entry); err != nil {
			return nil
		}
		insertLatestFile(&files, newLsjsonFile(entry), limit)
	}
	return files
}

func decodeLsjsonLines(out string, limit int) []types.FileChange {
	scanner := bufio.NewScanner(strings.NewReader(out))
	scanner.Buffer(make([]byte, 64*1024), 1024*1024)

	files := make([]types.FileChange, 0, limit)
	for scanner.Scan() {
		entry, ok := parseLsjsonLine(scanner.Text())
		if !ok {
			continue
		}
		insertLatestFile(&files, newLsjsonFile(entry), limit)
	}
	if len(files) == 0 {
		return nil
	}
	return files
}

// trimLsjsonArrayLine strips the array punctuation rclone writes around a
// streamed lsjson entry so one line can be decoded on its own. Non-JSON lines
// (rclone notices interleaved on the stream) are reported as not decodable.
func trimLsjsonArrayLine(raw string) (string, bool) {
	line := strings.TrimSpace(raw)
	if line == "" {
		return "", false
	}
	line = strings.TrimPrefix(line, "[")
	line = strings.TrimSuffix(line, "]")
	line = strings.TrimSuffix(strings.TrimSpace(line), ",")
	line = strings.TrimSpace(line)
	if !strings.HasPrefix(line, "{") || !strings.HasSuffix(line, "}") {
		return "", false
	}
	return line, true
}

// parseLsjsonLine decodes one entry of the streamed lsjson array.
func parseLsjsonLine(raw string) (lsjsonEntry, bool) {
	line, ok := trimLsjsonArrayLine(raw)
	if !ok {
		return lsjsonEntry{}, false
	}

	var entry lsjsonEntry
	if err := json.Unmarshal([]byte(line), &entry); err != nil {
		return lsjsonEntry{}, false
	}
	if entry.Path == "" {
		return lsjsonEntry{}, false
	}
	return entry, true
}

func newLsjsonFile(entry lsjsonEntry) types.FileChange {
	return types.FileChange{
		Path: entry.Path, Status: types.StatusModified, ModifiedTime: parseLsjsonModTime(entry.ModTime),
	}
}

func parseLsjsonModTime(value *string) *time.Time {
	if value == nil {
		return nil
	}
	parsed, err := time.Parse(time.RFC3339, *value)
	if err != nil {
		return nil
	}
	utc := parsed.UTC()
	return &utc
}

func insertLatestFile(files *[]types.FileChange, file types.FileChange, limit int) {
	*files = append(*files, file)
	for i := len(*files) - 1; i > 0 && fileChangeNewer((*files)[i], (*files)[i-1]); i-- {
		(*files)[i], (*files)[i-1] = (*files)[i-1], (*files)[i]
	}
	if len(*files) > limit {
		*files = (*files)[:limit]
	}
}

func fileChangeNewer(a, b types.FileChange) bool {
	if a.ModifiedTime == nil {
		return false
	}
	if b.ModifiedTime == nil {
		return true
	}
	return a.ModifiedTime.After(*b.ModifiedTime)
}

// markNewFiles labels entries that were not in the previous listing as added.
// lsjson only reports existing files, so without the previous snapshot every
// entry would otherwise be reported as modified.
func markNewFiles(files, previous []types.FileChange) {
	if len(previous) == 0 {
		return
	}
	known := make(map[string]struct{}, len(previous))
	for _, file := range previous {
		known[file.Path] = struct{}{}
	}
	for i := range files {
		if files[i].Status != types.StatusModified {
			continue
		}
		if _, ok := known[files[i].Path]; !ok {
			files[i].Status = types.StatusAdded
		}
	}
}

func (w *Watcher) onLsjsonFinished(result lsjsonDone, syncDoneCh chan syncDone, aboutDoneCh chan aboutDone, lsjsonDoneCh chan lsjsonDone) {
	if result.ok {
		// Merge with recently deleted files
		files := result.files
		markNewFiles(files, w.lsjsonCache.LoadLsjson(result.localPath))
		for _, deletion := range readRecordedDeletions(result.localPath) {
			if !lo.ContainsBy(files, func(file types.FileChange) bool { return file.Path == deletion.Path }) {
				files = append(files, deletion)
			}
		}
		sortFilesByModTime(files)
		files = lo.Take(files, latestLsjsonLimit)

		w.withRemoteState(result.localPath, func(rs *RemoteState) {
			rs.LatestFiles = files
			rs.LatestFilesFetchedAt = time.Now().UTC()
		})
		w.lsjsonCache.SaveLsjson(result.localPath, files)
	}
	w.emitStatusUpdate()
	w.processNextCommand(result.rootRemote, syncDoneCh, aboutDoneCh, lsjsonDoneCh)
}

func (w *Watcher) loadLsjsonCacheFromDisk() {
	w.mu.Lock()
	loaded := false
	for _, remote := range enabledRemotes(w.Cfg.RcloneWatcher.Remotes) {
		if cached := w.lsjsonCache.LoadLsjson(remote.LocalPath); cached != nil {
			rs := w.state.getRemoteState(remote.LocalPath)
			rs.LatestFiles = cached
			rs.LatestFilesFetchedAt = cacheFileModTime(lsjsonCachePath(remote.LocalPath))
			loaded = true
		}
		if cached := w.lsjsonCache.LoadAbout(remote.LocalPath); cached != nil {
			w.state.getRemoteState(remote.LocalPath).AboutInfo = cached
			loaded = true
		}
	}
	w.mu.Unlock()

	// GetLatestFiles reads the published snapshot, and the tray publishes the
	// widget status before any listing has finished. Without this update a
	// restart would show no file history until the next lsjson run, even though
	// the cached listing was restored here.
	if loaded {
		w.emitStatusUpdate()
	}
}
