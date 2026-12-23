//go:build !deadlock

package watchlist

import "sync"

type watchlistMutex = sync.Mutex
type watchlistRWMutex = sync.RWMutex
