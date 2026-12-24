//go:build !deadlock

// Standard mutex aliases used by default builds.

package core

import "sync"

type WatchlistMutex = sync.Mutex
type WatchlistRWMutex = sync.RWMutex
