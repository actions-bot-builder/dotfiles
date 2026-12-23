// Lock paths and storage locking for the history store.

package history

import (
	"context"
	"crypto/sha256"
	"encoding/hex"
	"os"
	"path/filepath"
	"time"

	"github.com/actions-bot-builder/dotfiles/libs/go-common/filelock"
)

// Spelled out instead of reusing config.PluginDirName: config imports this
// package for the Dolphin export, so the dependency cannot point back.
const pluginDirName = "omnitray-rclone-plugin"

// LockPath is outside the synchronization tree and remains stable while held.
func LockPath(root string) string {
	digest := rootDigest(root)
	return filepath.Join(stateDirectory(), pluginDirName, "history-locks", hex.EncodeToString(digest[:])+".lock")
}

func pendingStateLockPath(root string) string {
	digest := rootDigest(root)
	return filepath.Join(stateDirectory(), pluginDirName, "history-locks", hex.EncodeToString(digest[:])+".pending.lock")
}

func rootDigest(root string) [32]byte {
	if canonical, err := filepath.EvalSymlinks(root); err == nil {
		root = canonical
	} else if absolute, err := filepath.Abs(root); err == nil {
		root = absolute
	}
	return sha256.Sum256([]byte(filepath.Clean(root)))
}

func stateDirectory() string {
	if stateHome := os.Getenv("XDG_STATE_HOME"); filepath.IsAbs(stateHome) {
		return stateHome
	}
	if home, err := os.UserHomeDir(); err == nil {
		return filepath.Join(home, ".local", "state")
	}
	return os.TempDir()
}

// Lock waits cancellably for the root's process-shared lock.
func Lock(ctx context.Context, root string) (func(), error) {
	path := LockPath(root)
	for {
		release, err := filelock.TryLockPaths(path)
		if err == nil {
			return release, nil
		}
		select {
		case <-ctx.Done():
			return nil, ctx.Err()
		case <-time.After(100 * time.Millisecond):
		}
	}
}

func lockPendingState(root string) (func(), error) {
	return filelock.LockPaths(pendingStateLockPath(root))
}
