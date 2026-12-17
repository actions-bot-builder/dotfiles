package watchlist

import (
	"context"
	"reflect"
	"testing"

	"github.com/stretchr/testify/require"
)

func TestMixedMutationsReplayAndCompactionConverge(t *testing.T) {
	store := setupEventStoreTest(t)
	baseDir := getBaseDir()
	const id = "tt7000094"

	created, _ := addOrUpdateItem(context.Background(), CreateItemPayload{
		ID: id, Type: MediaTypeTV, Title: "Mixed mutation",
	}, false)
	require.True(t, created)
	_, err := PatchItemWithOperationID(id, PatchItemPayload{
		Synopsis: new("manual synopsis"), TotalUnits: new(uint32(2)),
	}, "mixed-manual-patch")
	require.NoError(t, err)

	updated, _ := addOrUpdateItem(context.Background(), CreateItemPayload{
		ID: id, Type: MediaTypeTV, Title: "Mixed mutation",
		Synopsis: new("provider synopsis"), TotalUnits: new(uint32(4)),
	}, false)
	require.True(t, updated)

	require.NoError(t, SaveWatchOrderRecord(baseDir, WatchOrderRecord{
		AniListID: 42, WatchlistID: id, Title: "Mixed mutation",
		Items: []WatchOrderStoredEntry{
			{ID: 42, TitleEnglish: "Mixed mutation", Section: WatchOrderSectionMain},
			{ID: 43, TitleEnglish: "Mixed OVA", Section: WatchOrderSectionSideStory},
		},
	}))
	require.NoError(t, updateItemWatchOrderState(id, func(item *MediaItem) {
		item.TotalUnits = new(uint32(5))
	}))
	require.NoError(t, SetProgress(id, SetProgressPayload{Progress: new(uint32(3))}))

	deleted, ok := DeleteItemIfExists(id)
	require.True(t, ok)
	require.True(t, deleted)
	restored, err := RestoreItem(id)
	require.NoError(t, err)
	require.NotNil(t, restored)
	_, err = PatchItemWithOperationID(id, PatchItemPayload{
		Type: new(MediaTypeMovie),
	}, "mixed-movie-override")
	require.NoError(t, err)

	store.InvalidateCache()
	beforeCompact, err := store.LoadState(context.Background())
	require.NoError(t, err)
	_, err = store.Load(context.Background())
	require.NoError(t, err)
	compacted, err := store.Compact(context.Background(), true, 1)
	require.NoError(t, err)
	require.True(t, compacted)
	store.InvalidateCache()
	afterCompact, err := store.LoadState(context.Background())
	require.NoError(t, err)
	cold, err := NewJSONLStore(store.rootDir, store.nodeID)
	require.NoError(t, err)
	replayed, err := cold.LoadState(context.Background())
	require.NoError(t, err)

	require.True(t, reflect.DeepEqual(beforeCompact, afterCompact),
		"compaction must preserve the state visible before its snapshot write")
	require.True(t, reflect.DeepEqual(afterCompact, replayed),
		"cold replay after compaction must converge with the live store")
	item := replayed.Items[id]
	require.Equal(t, MediaTypeMovie, item.Type)
	require.Nil(t, item.Synopsis, "the movie override must clear show-only provider metadata")
	require.Nil(t, item.TotalUnits, "the movie override must clear the old season count")
}
