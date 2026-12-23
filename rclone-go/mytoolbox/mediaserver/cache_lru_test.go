package mediaserver

import (
	"fmt"
	"testing"

	"github.com/stretchr/testify/require"
)

// Clearing the cache on overflow re-ran ffprobe for every file in a re-browsed
// folder; only the least recently used entry has to go.
func TestProbeCacheEvictsOnlyTheLeastRecentlyUsedEntry(t *testing.T) {
	ms := &mediaServer{probeCache: make(map[string]cachedProbe)}
	for i := 0; i < probeMaxCacheEntries; i++ {
		ms.probeCache[fmt.Sprintf("file-%d", i)] = cachedProbe{used: ms.touchProbeLocked()}
	}

	evictLeastUsed(ms.probeCache, func(entry cachedProbe) uint64 { return entry.used })

	require.Len(t, ms.probeCache, probeMaxCacheEntries-1)
	require.NotContains(t, ms.probeCache, "file-0")
	require.Contains(t, ms.probeCache, "file-1")
	require.Contains(t, ms.probeCache, fmt.Sprintf("file-%d", probeMaxCacheEntries-1))
}

// A hit has to refresh the stamp, or a folder browsed every day would still be
// evicted in favour of a file opened once.
func TestProbeCacheHitRefreshesItsStamp(t *testing.T) {
	ms := &mediaServer{probeCache: make(map[string]cachedProbe)}
	ms.probeCache["old"] = cachedProbe{used: ms.touchProbeLocked()}
	for i := 0; i < probeMaxCacheEntries-1; i++ {
		ms.probeCache[fmt.Sprintf("file-%d", i)] = cachedProbe{used: ms.touchProbeLocked()}
	}

	cached := ms.probeCache["old"]
	cached.used = ms.touchProbeLocked()
	ms.probeCache["old"] = cached
	evictLeastUsed(ms.probeCache, func(entry cachedProbe) uint64 { return entry.used })

	require.Contains(t, ms.probeCache, "old")
	require.NotContains(t, ms.probeCache, "file-0")
}

func TestFrameCacheEvictsOneFrameInsteadOfClearing(t *testing.T) {
	ms := &mediaServer{frameCache: make(map[string]cachedFrame)}
	for i := 0; i < frameMaxCacheEntries; i++ {
		ms.frameCache[fmt.Sprintf("key-%d", i)] = cachedFrame{data: []byte{byte(i)}, used: ms.touchFrameLocked()}
	}

	evictLeastUsed(ms.frameCache, func(entry cachedFrame) uint64 { return entry.used })

	require.Len(t, ms.frameCache, frameMaxCacheEntries-1)
	require.NotContains(t, ms.frameCache, "key-0")
	require.Equal(t, []byte{1}, ms.frameCache["key-1"].data)
}
