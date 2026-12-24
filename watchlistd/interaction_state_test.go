package watchlist

import (
	"context"
	"reflect"
	"testing"

	app "github.com/actions-bot-builder/dotfiles/watchlistd/app"
	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	storage "github.com/actions-bot-builder/dotfiles/watchlistd/storage"
	watchorder "github.com/actions-bot-builder/dotfiles/watchlistd/watchorder"
	"github.com/stretchr/testify/require"
)

func TestMixedMutationsReplayAndCompactionConverge(t *testing.T) {
	store := setupEventStoreTest(t)
	baseDir := core.GetBaseDir()
	const id = "tt7000094"

	created, _ := storage.AddOrUpdateItemWithRefresh(context.Background(), core.CreateItemPayload{
		ID: id, Type: core.MediaTypeTV, Title: "Mixed mutation",
	}, false)
	require.True(t, created)
	_, err := storage.PatchItemWithOperationID(id, core.PatchItemPayload{
		Synopsis: new("manual synopsis"), TotalUnits: new(uint32(2)),
	}, "mixed-manual-patch")
	require.NoError(t, err)

	updated, _ := storage.AddOrUpdateItemWithRefresh(context.Background(), core.CreateItemPayload{
		ID: id, Type: core.MediaTypeTV, Title: "Mixed mutation",
		Synopsis: new("provider synopsis"), TotalUnits: new(uint32(4)),
	}, false)
	require.True(t, updated)

	require.NoError(t, app.SaveWatchOrderRecord(baseDir, watchorder.WatchOrderRecord{
		AniListID: 42, WatchlistID: id, Title: "Mixed mutation",
		Items: []watchorder.WatchOrderStoredEntry{
			{ID: 42, TitleEnglish: "Mixed mutation", Section: watchorder.WatchOrderSectionMain},
			{ID: 43, TitleEnglish: "Mixed OVA", Section: watchorder.WatchOrderSectionSideStory},
		},
	}))
	require.NoError(t, storage.UpdateItemWatchOrderState(id, func(item *core.MediaItem) {
		item.TotalUnits = new(uint32(5))
	}))
	require.NoError(t, storage.SetProgress(id, core.SetProgressPayload{Progress: new(uint32(3))}))

	deleted, ok := storage.DeleteItemIfExists(id)
	require.True(t, ok)
	require.True(t, deleted)
	restored, err := storage.RestoreItem(id)
	require.NoError(t, err)
	require.NotNil(t, restored)
	_, err = storage.PatchItemWithOperationID(id, core.PatchItemPayload{
		Type: new(core.MediaTypeMovie),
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
	cold, err := storage.NewJSONLStore(store.RootDir, store.NodeID)
	require.NoError(t, err)
	replayed, err := cold.LoadState(context.Background())
	require.NoError(t, err)

	require.True(t, reflect.DeepEqual(beforeCompact, afterCompact),
		"compaction must preserve the state visible before its snapshot write")
	require.True(t, reflect.DeepEqual(afterCompact, replayed),
		"cold replay after compaction must converge with the live store")
	item := replayed.Items[id]
	require.Equal(t, core.MediaTypeMovie, item.Type)
	require.Nil(t, item.Synopsis, "the movie override must clear show-only provider metadata")
	require.Nil(t, item.TotalUnits, "the movie override must clear the old season count")
}
