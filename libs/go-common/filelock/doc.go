// Package filelock provides cross-process advisory locking of state
// directories via flock on a `.watchlist.lock` file inside each directory.
// Linux acquires real locks; other platforms return no-op releases so callers
// need no build tags.
package filelock
