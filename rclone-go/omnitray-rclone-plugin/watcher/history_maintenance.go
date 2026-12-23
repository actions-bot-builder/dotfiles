// Periodically prunes expired local file history.

package watcher

import (
	"context"
	"log/slog"
	"time"

	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/config"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/history"
)

func (w *Watcher) maintainHistory(ctx context.Context, remote *config.RcloneRemoteConfig) {
	prune := func() {
		release, err := history.Lock(ctx, remote.LocalPath)
		if err != nil {
			return
		}
		defer release()
		store := history.NewStore(remote.LocalPath, remote.FileHistory.Directory)
		removed, err := store.Prune(remote.FileHistory.Retention, time.Now())
		if err != nil {
			slog.Warn("Failed to prune local file history", "root", remote.LocalPath, "error", err)
			return
		}
		if removed > 0 {
			slog.Info("Pruned expired local file history", "root", remote.LocalPath, "files", removed)
		}
	}

	prune()
	ticker := time.NewTicker(time.Hour)
	defer ticker.Stop()
	for {
		select {
		case <-ctx.Done():
			return
		case <-ticker.C:
			prune()
		}
	}
}
