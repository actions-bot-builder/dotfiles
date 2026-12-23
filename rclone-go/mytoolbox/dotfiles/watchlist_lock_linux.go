//go:build linux

package dotfiles

import (
	"path/filepath"

	"github.com/actions-bot-builder/dotfiles/libs/go-common/filelock"
)

// lockWatchlistFiles serialises Git working-tree operations with the
// event-store writer: locks the watchlist root (held by mutations via
// lockStorageFiles) and the events journal (held by Append/Compact) in the
// same root -> events order used by the watchlist package.
func lockWatchlistFiles(repoPath string) (func(), error) {
	baseDir := filepath.Join(repoPath, filepath.FromSlash(watchlistBaseRelDir))
	return filelock.Lock(baseDir, filepath.Join(repoPath, filepath.FromSlash(watchlistEventsRelDir)))
}
