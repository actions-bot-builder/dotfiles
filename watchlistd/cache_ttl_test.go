package watchlist

import (
	"testing"
	"time"

	"github.com/stretchr/testify/require"
)

func stringSliceClone(values []string) []string {
	return append([]string(nil), values...)
}

func TestTTLCacheExpiresAndEvictsItsOldestEntry(t *testing.T) {
	clock := time.Date(2026, 12, 1, 12, 0, 0, 0, time.UTC)
	fresh := newTTLCache[string, []string](time.Hour, 2, stringSliceClone)
	fresh.now = func() time.Time { return clock }
	fresh.put("a", []string{"a"})
	got, ok := fresh.get("a")
	require.True(t, ok)
	require.Equal(t, []string{"a"}, got)

	// A full cache drops the entry fetched longest ago, not the newest one.
	clock = clock.Add(time.Minute)
	fresh.put("b", []string{"b"})
	clock = clock.Add(time.Minute)
	fresh.put("c", []string{"c"})
	_, ok = fresh.get("a")
	require.False(t, ok, "the oldest entry must be the one evicted")
	_, ok = fresh.get("b")
	require.True(t, ok)
	_, ok = fresh.get("c")
	require.True(t, ok)

	// Keys whose zero value looks like "unset" (an int id of 0) are evicted like
	// any other: the old hand-rolled caches used 0 as their "nothing yet" marker.
	ints := newTTLCache[int, string](time.Hour, 1, func(value string) string { return value })
	ints.put(0, "zero")
	ints.put(1, "one")
	_, ok = ints.get(0)
	require.False(t, ok)

	expired := newTTLCache[string, []string](time.Hour, 4, stringSliceClone)
	expired.now = func() time.Time { return clock }
	expired.put("a", []string{"a"})
	clock = clock.Add(2 * time.Hour)
	_, ok = expired.get("a")
	require.False(t, ok)
}

func TestTTLCacheHandsOutCopies(t *testing.T) {
	cache := newTTLCache[string, []string](time.Hour, 4, stringSliceClone)
	inserted := []string{"keep"}
	cache.put("key", inserted)
	inserted[0] = "caller mutated its own slice"

	first, ok := cache.get("key")
	require.True(t, ok)
	require.Equal(t, []string{"keep"}, first)

	first[0] = "caller mutated the answer"
	second, ok := cache.get("key")
	require.True(t, ok)
	require.Equal(t, []string{"keep"}, second, "a caller must not be able to poison the cache")
}
