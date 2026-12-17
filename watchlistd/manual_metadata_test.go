package watchlist

import (
	"context"
	"testing"

	"github.com/stretchr/testify/require"
)

func TestManualMetadataSurvivesStaleSidecarAfterCompaction(t *testing.T) {
	store := setupEventStoreTest(t)
	const id = "tt9200022"
	SaveItem(MediaItem{ID: id, Type: MediaTypeTV, Title: "Manual metadata"})
	require.True(t, updateItemTVMazeMetadata(MediaItem{ID: id},
		MediaItem{ID: id, Status: ptr(string(mediaStatusRunning)), Synopsis: ptr("provider synopsis")}))
	patch := PatchItemPayload{Synopsis: ptr(""), Status: ptr(string(mediaStatusEnded))}
	_, err := PatchItemWithOperationID(id, patch, "manual-metadata")
	require.NoError(t, err)
	compacted, err := store.Compact(context.Background(), true, 1)
	require.NoError(t, err)
	require.True(t, compacted)

	writeDerivedMetadataForTest(t, store.rootDir,
		`{"tt9200022":{"status":"Running","synopsis":"provider synopsis","latest_season":5}}`)
	cold, err := NewJSONLStore(store.rootDir, "peer")
	require.NoError(t, err)
	item, found, err := cold.LoadItem(context.Background(), id)
	require.NoError(t, err)
	require.True(t, found)
	require.Nil(t, item.Synopsis)
	require.Equal(t, string(mediaStatusEnded), *item.Status)
	require.Equal(t, uint32(5), *item.TotalUnits, "unowned fields still follow the provider")
}
