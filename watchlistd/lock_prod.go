//go:build !deadlock

// Standard mutex aliases used by default builds.

package watchlist

import "sync"

type watchlistMutex = sync.Mutex
type watchlistRWMutex = sync.RWMutex
