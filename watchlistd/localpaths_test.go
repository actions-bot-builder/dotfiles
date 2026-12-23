package watchlist

import (
	"testing"
	"time"

	"github.com/stretchr/testify/assert"
	"github.com/stretchr/testify/require"
)

// The inventory is a full filesystem walk, and the watchlist revision used to
// change on every playback progress tick, so each of those forced a rescan on
// the next listing. Only identity metadata may invalidate it.
func TestLocalPathMarkerTracksIdentityNotProgress(t *testing.T) {
	baseDir := newTestStorage(t)
	store, err := NewJSONLStore(baseDir, "node-test")
	require.NoError(t, err)
	SetEventStore(store)

	item := MediaItem{
		ID: "tt1234567", Title: "Some Show", Type: MediaTypeTV,
		AddedAt:  time.Date(2026, 12, 1, 0, 0, 0, 0, time.UTC),
		Progress: ptr(uint32(1)),
	}
	SaveItem(item)
	before := localPathConfigMarker(baseDir)

	item.Progress = ptr(uint32(2))
	SaveItem(item)
	require.Equal(t, before, localPathConfigMarker(baseDir),
		"a progress update must not invalidate the local path inventory")

	item.Title = "Renamed Show"
	SaveItem(item)
	require.NotEqual(t, before, localPathConfigMarker(baseDir),
		"a rename changes which local file matches")
}

func TestPruneExpiredLocalPathCacheDropsStaleEntries(t *testing.T) {
	invalidateLocalPathCache()
	t.Cleanup(invalidateLocalPathCache)

	now := time.Now()
	localPathCacheMu.Lock()
	localPathCache["stale"] = localPathIndexEntry{
		loadedAt: now.Add(-localPathCacheTTL - time.Second),
		paths:    map[string]string{"tt1": "/tmp/a"},
	}
	localPathCache["fresh"] = localPathIndexEntry{
		loadedAt: now,
		paths:    map[string]string{"tt2": "/tmp/b"},
	}
	localPathCacheMu.Unlock()

	pruneExpiredLocalPathCache()

	localPathCacheMu.Lock()
	_, hasStale := localPathCache["stale"]
	_, hasFresh := localPathCache["fresh"]
	localPathCacheMu.Unlock()

	assert.False(t, hasStale)
	assert.True(t, hasFresh)
}
