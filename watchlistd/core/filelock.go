// The watchlist storage lock convention: flock ".watchlist.lock" inside a
// directory, or the named file itself. go-common's filelock is a no-op off
// Linux, so callers need no build tags of their own.
package core

import "github.com/actions-bot-builder/dotfiles/libs/go-common/filelock"

func AcquireWatchlistLock(dir string) (func(), error) {
	return filelock.Lock(dir)
}

func TryAcquireWatchlistLock(dir string) (func(), error) {
	return filelock.TryLock(dir)
}
