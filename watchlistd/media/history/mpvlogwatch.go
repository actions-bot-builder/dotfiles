// Follows mpv's history log so a new entry starts a history export.

package history

import (
	"context"
	"log/slog"
	"os"
	"path/filepath"
	"strings"
	"time"

	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray"
	"github.com/fsnotify/fsnotify"
)

const (
	// mpvLogWatchQuiet coalesces the burst of writes one playback produces:
	// mpv appends a resume entry when a file loads, rewrites the log to replace
	// that entry with the real stop, and trims the log when it grows.
	mpvLogWatchQuiet = 750 * time.Millisecond
	// mpvLogWatchMaxWait bounds how long continuous writes may defer an export.
	mpvLogWatchMaxWait = 5 * time.Second
)

// mpvLogFallbackEnabled reports whether the mpv history log is still followed.
// Players report their own stops to POST /api/playback, so following the log is
// opt-in: it is only needed by a player that cannot reach the daemon.
func MpvLogFallbackEnabled() bool {
	switch strings.ToLower(strings.TrimSpace(os.Getenv("MYTOOLBOX_MPV_LOG_FALLBACK"))) {
	case "1", "true", "yes", "on":
		return true
	}
	return false
}

func WatchMpvHistoryLog(ctx context.Context, baseDir, mpvPath string) {
	WatchMpvHistoryLogWithReport(ctx, baseDir, mpvPath, nil)
}

func WatchMpvHistoryLogWithReport(ctx context.Context, baseDir, mpvPath string, reportExport func(error)) {
	if mpvPath == "" {
		return
	}
	watcher, err := fsnotify.NewWatcher()
	if err != nil {
		slog.Warn("Watchlist: cannot watch the mpv history log, falling back to polling", "error", err)
		return
	}
	defer func() {
		if closeErr := watcher.Close(); closeErr != nil {
			slog.Warn("Watchlist: failed to close the mpv history watcher", "error", closeErr)
		}
	}()

	logDir := filepath.Dir(mpvPath)
	addWatches := func() {
		// The directory is watched too: mpv recreates the log on trim, and a
		// file-only watch would then go silent for the rest of the session.
		if dirErr := watcher.Add(logDir); dirErr != nil {
			slog.Warn("Watchlist: cannot watch the mpv history directory", "path", logDir, "error", dirErr)
		}
		if fileErr := watcher.Add(mpvPath); fileErr != nil {
			slog.Warn("Watchlist: cannot watch the mpv history log yet", "path", mpvPath, "error", fileErr)
		}
	}
	addWatches()

	debounce := omnitray.NewDebounce(mpvLogWatchQuiet, mpvLogWatchMaxWait)
	defer debounce.Stop()

	for {
		select {
		case <-ctx.Done():
			return
		case event, ok := <-watcher.Events:
			if !ok {
				return
			}
			if filepath.Clean(event.Name) != filepath.Clean(mpvPath) {
				continue
			}
			if event.Has(fsnotify.Create) || event.Has(fsnotify.Remove) || event.Has(fsnotify.Rename) {
				addWatches()
			}
			debounce.Trigger(time.Now())
		case <-debounce.C():
			if !debounce.Due(time.Now()) {
				continue
			}
			debounce.Reset()
			if _, err := ExportAppendedWatchHistory(ctx, baseDir, ""); err != nil {
				slog.Error("Watchlist: watch history export after an mpv log write failed", "error", err)
				if reportExport != nil {
					reportExport(err)
				}
			} else if reportExport != nil {
				reportExport(nil)
			}
		case err, ok := <-watcher.Errors:
			if !ok {
				return
			}
			slog.Warn("Watchlist: mpv history watcher error", "error", err)
		}
	}
}
