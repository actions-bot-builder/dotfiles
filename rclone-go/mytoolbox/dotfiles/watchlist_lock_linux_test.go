//go:build linux

package dotfiles

import (
	"os"
	"path/filepath"
	"syscall"
	"testing"
)

func TestWatchlistLockCoversRootAndEventJournal(t *testing.T) {
	repoPath := t.TempDir()
	unlock, err := lockWatchlistFiles(repoPath)
	if err != nil {
		t.Fatalf("lock watchlist: %v", err)
	}

	for _, relative := range []string{
		filepath.FromSlash(watchlistBaseRelDir),
		filepath.FromSlash(watchlistEventsRelDir),
	} {
		path := filepath.Join(repoPath, relative, ".watchlist.lock")
		file, openErr := os.OpenFile(path, os.O_CREATE|os.O_RDWR, 0600)
		if openErr != nil {
			unlock()
			t.Fatalf("open %s: %v", path, openErr)
		}
		lockErr := syscall.Flock(int(file.Fd()), syscall.LOCK_EX|syscall.LOCK_NB)
		_ = file.Close()
		if lockErr == nil {
			unlock()
			t.Fatalf("watchlist lock did not cover %s", path)
		}
	}

	unlock()

	eventLockPath := filepath.Join(repoPath, ".config", "mymedia", "events", ".watchlist.lock")
	file, err := os.OpenFile(eventLockPath, os.O_CREATE|os.O_RDWR, 0600)
	if err != nil {
		t.Fatalf("open %s: %v", eventLockPath, err)
	}
	defer file.Close()
	if err := syscall.Flock(int(file.Fd()), syscall.LOCK_EX|syscall.LOCK_NB); err != nil {
		t.Fatalf("event journal lock was not released: %v", err)
	}
	_ = syscall.Flock(int(file.Fd()), syscall.LOCK_UN)
}
