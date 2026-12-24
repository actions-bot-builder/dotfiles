package watchlist

import (
	"testing"
	"time"

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	"github.com/stretchr/testify/require"
)

func stringSliceClone(values []string) []string {
	return append([]string(nil), values...)
}

func TestTTLCacheExpiresAndEvictsItsOldestEntry(t *testing.T) {
	clock := time.Date(2026, 12, 1, 12, 0, 0, 0, time.UTC)
	fresh := core.NewTTLCache[string, []string](time.Hour, 2, stringSliceClone)
	fresh.Now = func() time.Time { return clock }
	fresh.Put("a", []string{"a"})
	got, ok := fresh.Get("a")
	require.True(t, ok)
	require.Equal(t, []string{"a"}, got)

	// A full cache drops the entry fetched longest ago, not the newest one.
	clock = clock.Add(time.Minute)
	fresh.Put("b", []string{"b"})
	clock = clock.Add(time.Minute)
	fresh.Put("c", []string{"c"})
	_, ok = fresh.Get("a")
	require.False(t, ok, "the oldest entry must be the one evicted")
	_, ok = fresh.Get("b")
	require.True(t, ok)
	_, ok = fresh.Get("c")
	require.True(t, ok)

	// Keys whose zero value looks like "unset" (an int id of 0) are evicted like
	// any other: the old hand-rolled caches used 0 as their "nothing yet" marker.
	ints := core.NewTTLCache[int, string](time.Hour, 1, func(value string) string { return value })
	ints.Put(0, "zero")
	ints.Put(1, "one")
	_, ok = ints.Get(0)
	require.False(t, ok)

	expired := core.NewTTLCache[string, []string](time.Hour, 4, stringSliceClone)
	expired.Now = func() time.Time { return clock }
	expired.Put("a", []string{"a"})
	clock = clock.Add(2 * time.Hour)
	_, ok = expired.Get("a")
	require.False(t, ok)
}

func TestTTLCacheHandsOutCopies(t *testing.T) {
	cache := core.NewTTLCache[string, []string](time.Hour, 4, stringSliceClone)
	inserted := []string{"keep"}
	cache.Put("key", inserted)
	inserted[0] = "caller mutated its own slice"

	first, ok := cache.Get("key")
	require.True(t, ok)
	require.Equal(t, []string{"keep"}, first)

	first[0] = "caller mutated the answer"
	second, ok := cache.Get("key")
	require.True(t, ok)
	require.Equal(t, []string{"keep"}, second, "a caller must not be able to poison the cache")
}
