// Runs background sweeps for stale public-link records.

package watcher

import (
	"context"
	"log/slog"
	"net/http"
	"path/filepath"
	"time"

	"github.com/actions-bot-builder/dotfiles/libs/go-common/filelock"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/links"
)

// linkSweepClient bounds one share-URL probe. A slow probe only delays the
// sweep; it never marks a record stale.
var linkSweepClient = &http.Client{Timeout: 10 * time.Second}

// sweepStaleLinks drops the share records for remotePath that its provider no
// longer serves, which is how a link revoked or expired in the web UI stops
// keeping its Dolphin emblem. It runs off the event loop because every record
// costs a network round trip and nothing else in the sync path waits on it.
func (w *Watcher) sweepStaleLinks(remotePath string) {
	dir := w.Cfg.LinksDir()
	if dir == "" {
		return
	}
	go func() {
		// The records live in the dotfiles-sync worktree, which mytoolbox's git
		// watcher may be committing right now. Skipping means the next sync
		// sweeps instead; blocking would stall the watcher behind a network
		// round trip per record.
		if repoPath := w.Cfg.DotfilesRepoPath; repoPath != "" {
			unlock, err := filelock.TryLockPaths(filepath.Join(repoPath, ".git", filelock.DotfilesSyncLockName))
			if err != nil {
				slog.Debug("Skipped stale share link sweep: dotfiles-sync is locked", "dir", dir, "error", err)
				return
			}
			defer unlock()
		}
		removed, err := links.Sweep(context.Background(), dir, remotePath, linkSweepClient)
		if err != nil {
			slog.Warn("Failed to remove stale share links", "dir", dir, "error", err)
		}
		if len(removed) > 0 {
			slog.Info("Removed stale share links", "remote", remotePath, "count", len(removed))
		}
	}()
}
