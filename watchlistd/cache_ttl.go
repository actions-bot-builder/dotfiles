// A small bounded TTL cache, used by the provider clients.

package watchlist

import (
	"context"
	"time"
)

// ttlCache answers the same provider query twice without paying for it again.
// An entry older than ttl is a miss, and a full cache evicts the entry fetched
// longest ago, so a daemon that runs for weeks stays bounded.
type ttlCache[K comparable, V any] struct {
	mu       watchlistMutex
	entries  map[K]ttlCacheEntry[V]
	ttl      time.Duration
	capacity int
	// clone copies a value on the way in and out: callers must never be able to
	// mutate what an earlier caller got back.
	clone func(V) V
	// now is the fetcher's clock; tests move it instead of sleeping.
	now func() time.Time
}

type ttlCacheEntry[V any] struct {
	value   V
	fetched time.Time
}

func newTTLCache[K comparable, V any](ttl time.Duration, capacity int, clone func(V) V) *ttlCache[K, V] {
	return &ttlCache[K, V]{
		entries:  make(map[K]ttlCacheEntry[V]),
		ttl:      ttl,
		capacity: capacity,
		clone:    clone,
		now:      time.Now,
	}
}

func (cache *ttlCache[K, V]) get(key K) (V, bool) {
	cache.mu.Lock()
	defer cache.mu.Unlock()
	entry, ok := cache.entries[key]
	if !ok || cache.now().Sub(entry.fetched) > cache.ttl {
		var zero V
		return zero, false
	}
	return cache.clone(entry.value), true
}

func (cache *ttlCache[K, V]) put(key K, value V) {
	cache.mu.Lock()
	defer cache.mu.Unlock()
	if _, exists := cache.entries[key]; !exists && len(cache.entries) >= cache.capacity {
		cache.evictOldestLocked()
	}
	cache.entries[key] = ttlCacheEntry[V]{value: cache.clone(value), fetched: cache.now()}
}

func (cache *ttlCache[K, V]) evictOldestLocked() {
	var oldestKey K
	var oldest time.Time
	for candidate, entry := range cache.entries {
		if oldest.IsZero() || entry.fetched.Before(oldest) {
			oldestKey, oldest = candidate, entry.fetched
		}
	}
	delete(cache.entries, oldestKey)
}

// inflightGroup coalesces concurrent calls for the same key into one provider
// request. Waiters stop waiting when their own context is cancelled; the leader
// owns the request context.
type inflightGroup[T any] struct {
	mu    watchlistMutex
	calls map[string]*inflightCall[T]
}

type inflightCall[T any] struct {
	done  chan struct{}
	value T
	err   error
}

func (group *inflightGroup[T]) do(ctx context.Context, key string, fn func() (T, error)) (T, error) {
	group.mu.Lock()
	if group.calls == nil {
		group.calls = make(map[string]*inflightCall[T])
	}
	if call, ok := group.calls[key]; ok {
		group.mu.Unlock()
		select {
		case <-call.done:
			return call.value, call.err
		case <-ctx.Done():
			var zero T
			return zero, ctx.Err()
		}
	}
	call := &inflightCall[T]{done: make(chan struct{})}
	group.calls[key] = call
	group.mu.Unlock()

	defer func() {
		group.mu.Lock()
		if group.calls[key] == call {
			delete(group.calls, key)
		}
		group.mu.Unlock()
	}()

	value, err := fn()
	call.value, call.err = value, err
	close(call.done)
	return value, err
}
