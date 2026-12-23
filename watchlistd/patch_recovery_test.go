package watchlist

import (
	"net/http"
	"os"
	"path/filepath"
	"testing"

	"github.com/samber/lo"
	"github.com/stretchr/testify/require"
)

func TestPatchRecoversAfterRestartWhenTheProviderSidecarCannotBeWritten(t *testing.T) {
	store := setupEventStoreTest(t)
	const id = "tt9200021"
	const path = "/api/items/" + id
	SaveItem(MediaItem{ID: id, Type: MediaTypeTV, Title: "Recovery"})
	require.True(t, updateItemTVMazeMetadata(MediaItem{ID: id}, MediaItem{
		ID: id, Status: statusPtr(mediaStatusRunning), TotalUnits: ptr(uint32(2)), Synopsis: ptr("Provider synopsis"),
	}))

	sidecar := filepath.Join(store.rootDir, derivedMetadataFilename)
	staleMetadata, err := os.ReadFile(sidecar)
	require.NoError(t, err)
	require.NoError(t, os.Remove(sidecar))
	require.NoError(t, os.Mkdir(sidecar, 0o755))

	edit := patchRequestBody("edit-before-restart", PatchItemPayload{
		Notes: ptr("Saved note"), Status: statusPtr(mediaStatusEnded), TotalUnits: ptr(uint32(3)), Synopsis: ptr("Personal synopsis"),
	})
	failed := doJSON(t, newTestHandler(t), http.MethodPatch, path, edit)
	requireStatus(t, failed, http.StatusInternalServerError)
	require.NoError(t, os.Remove(sidecar))
	require.NoError(t, os.WriteFile(sidecar, staleMetadata, 0o600))

	// Open another store with the same journal and old provider sidecar. The
	// shared note already reached disk even though the caller saw an error.
	cold, err := NewJSONLStore(store.rootDir, "node-a")
	require.NoError(t, err)
	SetEventStore(cold)
	handler := newTestHandler(t)
	read := do(t, handler, http.MethodGet, path, nil)
	requireStatus(t, read, http.StatusOK)
	require.Equal(t, "Saved note", lo.FromPtr(decodeJSON[MediaItem](t, read).Notes))

	retried := doJSON(t, handler, http.MethodPatch, path, edit)
	requireStatus(t, retried, http.StatusOK)
	cold.InvalidateCache()
	read = do(t, handler, http.MethodGet, path, nil)
	requireStatus(t, read, http.StatusOK)
	item := decodeJSON[MediaItem](t, read)
	require.Equal(t, "Ended", lo.FromPtr(item.Status))
	require.Equal(t, "Personal synopsis", lo.FromPtr(item.Synopsis))
	require.Equal(t, uint32(3), lo.FromPtr(item.TotalUnits))
	require.Equal(t, "Saved note", lo.FromPtr(item.Notes))
}
