package watchlist

import (
	"context"
	"testing"

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	storage "github.com/actions-bot-builder/dotfiles/watchlistd/storage"
	"github.com/stretchr/testify/require"
)

func TestManualMetadataSurvivesStaleSidecarAfterCompaction(t *testing.T) {
	store := setupEventStoreTest(t)
	const id = "tt9200022"
	storage.SaveItem(core.MediaItem{ID: id, Type: core.MediaTypeTV, Title: "Manual metadata"})
	require.True(t, storage.UpdateItemTVMazeMetadata(core.MediaItem{ID: id},
		core.MediaItem{ID: id, Status: ptr(string(core.MediaStatusRunning)), Synopsis: ptr("provider synopsis")}))
	patch := core.PatchItemPayload{Synopsis: ptr(""), Status: ptr(string(core.MediaStatusEnded))}
	_, err := storage.PatchItemWithOperationID(id, patch, "manual-metadata")
	require.NoError(t, err)
	compacted, err := store.Compact(context.Background(), true, 1)
	require.NoError(t, err)
	require.True(t, compacted)

	writeDerivedMetadataForTest(t, store.RootDir,
		`{"tt9200022":{"status":"Running","synopsis":"provider synopsis","latest_season":5}}`)
	cold, err := storage.NewJSONLStore(store.RootDir, "peer")
	require.NoError(t, err)
	item, found, err := cold.LoadItem(context.Background(), id)
	require.NoError(t, err)
	require.True(t, found)
	require.Nil(t, item.Synopsis)
	require.Equal(t, string(core.MediaStatusEnded), *item.Status)
	require.Equal(t, uint32(5), *item.TotalUnits, "unowned fields still follow the provider")
}
