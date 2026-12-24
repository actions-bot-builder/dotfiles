package watchlist

import (
	"testing"
	"time"

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	lan "github.com/actions-bot-builder/dotfiles/watchlistd/media/lan"
	storage "github.com/actions-bot-builder/dotfiles/watchlistd/storage"
	"github.com/stretchr/testify/assert"
	"github.com/stretchr/testify/require"
)

// The inventory is a full filesystem walk, and the watchlist revision used to
// change on every playback progress tick, so each of those forced a rescan on
// the next listing. Only identity metadata may invalidate it.
func TestLocalPathMarkerTracksIdentityNotProgress(t *testing.T) {
	baseDir := newTestStorage(t)
	store, err := storage.NewJSONLStore(baseDir, "node-test")
	require.NoError(t, err)
	core.SetEventStore(store)

	item := core.MediaItem{
		ID: "tt1234567", Title: "Some Show", Type: core.MediaTypeTV,
		AddedAt:  time.Date(2026, 12, 1, 0, 0, 0, 0, time.UTC),
		Progress: ptr(uint32(1)),
	}
	storage.SaveItem(item)
	before := lan.LocalPathConfigMarker(baseDir)

	item.Progress = ptr(uint32(2))
	storage.SaveItem(item)
	require.Equal(t, before, lan.LocalPathConfigMarker(baseDir),
		"a progress update must not invalidate the local path inventory")

	item.Title = "Renamed Show"
	storage.SaveItem(item)
	require.NotEqual(t, before, lan.LocalPathConfigMarker(baseDir),
		"a rename changes which local file matches")
}

func TestPruneExpiredLocalPathCacheDropsStaleEntries(t *testing.T) {
	lan.InvalidateLocalPathCache()
	t.Cleanup(lan.InvalidateLocalPathCache)

	now := time.Now()
	lan.LocalPathCacheMu.Lock()
	lan.LocalPathCache["stale"] = lan.LocalPathIndexEntry{
		LoadedAt: now.Add(-lan.LocalPathCacheTTL - time.Second),
		Paths:    map[string]string{"tt1": "/tmp/a"},
	}
	lan.LocalPathCache["fresh"] = lan.LocalPathIndexEntry{
		LoadedAt: now,
		Paths:    map[string]string{"tt2": "/tmp/b"},
	}
	lan.LocalPathCacheMu.Unlock()

	lan.PruneExpiredLocalPathCache()

	lan.LocalPathCacheMu.Lock()
	_, hasStale := lan.LocalPathCache["stale"]
	_, hasFresh := lan.LocalPathCache["fresh"]
	lan.LocalPathCacheMu.Unlock()

	assert.False(t, hasStale)
	assert.True(t, hasFresh)
}
