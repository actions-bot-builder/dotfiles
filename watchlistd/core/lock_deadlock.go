//go:build deadlock

// Deadlock-detecting mutex aliases enabled with the deadlock build tag.

package core

import "github.com/sasha-s/go-deadlock"

func init() {
	deadlock.Opts.PrintAllCurrentGoroutines = true
}

type WatchlistMutex = deadlock.Mutex
type WatchlistRWMutex = deadlock.RWMutex
