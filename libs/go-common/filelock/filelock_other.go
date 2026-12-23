//go:build !linux

package filelock

// DotfilesSyncLockName is the advisory lock file for the dotfiles-sync
// worktree; see the Linux implementation for the contract.
const DotfilesSyncLockName = "dotfiles-sync.lock"

// Lock is a no-op on non-Linux platforms.
func Lock(...string) (func(), error) {
	return func() {}, nil
}

// TryLock is a no-op on non-Linux platforms.
func TryLock(...string) (func(), error) {
	return func() {}, nil
}

// LockPaths is a no-op on non-Linux platforms.
func LockPaths(...string) (func(), error) {
	return func() {}, nil
}

// TryLockPaths is a no-op on non-Linux platforms.
func TryLockPaths(...string) (func(), error) {
	return func() {}, nil
}
