//go:build deadlock

// Deadlock-detecting mutex aliases enabled with the deadlock build tag.

package watchlist

import "github.com/sasha-s/go-deadlock"

func init() {
	deadlock.Opts.PrintAllCurrentGoroutines = true
}

type watchlistMutex = deadlock.Mutex
type watchlistRWMutex = deadlock.RWMutex
