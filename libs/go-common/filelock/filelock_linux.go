//go:build linux

package filelock

import (
	"os"
	"path/filepath"
	"syscall"
)

// DotfilesSyncLockName is the advisory lock file for the dotfiles-sync
// worktree, kept inside .git/ so it can never be committed or synced. Every
// writer of that checkout locks the same name: mytoolbox's git watcher, the
// rclone plugin's link sweep, and setup-symlinks.sh (with flock(1)).
const DotfilesSyncLockName = "dotfiles-sync.lock"

// Lock flocks each dir's lock file (".watchlist.lock" inside it), in order. The
// returned release unlocks/closes in reverse order and is never nil.
func Lock(dirs ...string) (func(), error) {
	return acquirePaths(dirLockPaths(dirs), syscall.LOCK_EX)
}

// TryLock is Lock without blocking: fails when any lock is already held.
func TryLock(dirs ...string) (func(), error) {
	return acquirePaths(dirLockPaths(dirs), syscall.LOCK_EX|syscall.LOCK_NB)
}

// LockPaths flocks each file directly, creating parent directories, in order.
// Use it for a file that another process (or another language) also locks: both
// sides then name the same lock file, which a directory-wide lock cannot express.
func LockPaths(paths ...string) (func(), error) {
	return acquirePaths(paths, syscall.LOCK_EX)
}

// TryLockPaths is LockPaths without blocking.
func TryLockPaths(paths ...string) (func(), error) {
	return acquirePaths(paths, syscall.LOCK_EX|syscall.LOCK_NB)
}

func dirLockPaths(dirs []string) []string {
	paths := make([]string, 0, len(dirs))
	for _, dir := range dirs {
		paths = append(paths, filepath.Join(dir, ".watchlist.lock"))
	}
	return paths
}

func acquirePaths(paths []string, flags int) (func(), error) {
	files := make([]*os.File, 0, len(paths))
	release := func() {
		for index := len(files) - 1; index >= 0; index-- {
			_ = syscall.Flock(int(files[index].Fd()), syscall.LOCK_UN)
			_ = files[index].Close()
		}
	}
	for _, path := range paths {
		if err := os.MkdirAll(filepath.Dir(path), 0o750); err != nil {
			release()
			return nil, err
		}
		file, err := os.OpenFile(path, os.O_CREATE|os.O_RDWR, 0o600)
		if err != nil {
			release()
			return nil, err
		}
		for err = syscall.Flock(int(file.Fd()), flags); err == syscall.EINTR; {
			err = syscall.Flock(int(file.Fd()), flags)
		}
		if err != nil {
			_ = file.Close()
			release()
			return nil, err
		}
		files = append(files, file)
	}
	return release, nil
}
