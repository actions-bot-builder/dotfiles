package watchlist

import (
	"net/http"
	"os"
	"path/filepath"
	"testing"

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	storage "github.com/actions-bot-builder/dotfiles/watchlistd/storage"
	"github.com/samber/lo"
	"github.com/stretchr/testify/require"
)

func TestPatchRecoversAfterRestartWhenTheProviderSidecarCannotBeWritten(t *testing.T) {
	store := setupEventStoreTest(t)
	const id = "tt9200021"
	const path = "/api/items/" + id
	storage.SaveItem(core.MediaItem{ID: id, Type: core.MediaTypeTV, Title: "Recovery"})
	require.True(t, storage.UpdateItemTVMazeMetadata(core.MediaItem{ID: id}, core.MediaItem{
		ID: id, Status: statusPtr(core.MediaStatusRunning), TotalUnits: ptr(uint32(2)), Synopsis: ptr("Provider synopsis"),
	}))

	sidecar := filepath.Join(store.RootDir, storage.DerivedMetadataFilename)
	staleMetadata, err := os.ReadFile(sidecar)
	require.NoError(t, err)
	require.NoError(t, os.Remove(sidecar))
	require.NoError(t, os.Mkdir(sidecar, 0o755))

	edit := patchRequestBody("edit-before-restart", core.PatchItemPayload{
		Notes: ptr("Saved note"), Status: statusPtr(core.MediaStatusEnded), TotalUnits: ptr(uint32(3)), Synopsis: ptr("Personal synopsis"),
	})
	failed := doJSON(t, newTestHandler(t), http.MethodPatch, path, edit)
	requireStatus(t, failed, http.StatusInternalServerError)
	require.NoError(t, os.Remove(sidecar))
	require.NoError(t, os.WriteFile(sidecar, staleMetadata, 0o600))

	// Open another store with the same journal and old provider sidecar. The
	// shared note already reached disk even though the caller saw an error.
	cold, err := storage.NewJSONLStore(store.RootDir, "node-a")
	require.NoError(t, err)
	core.SetEventStore(cold)
	handler := newTestHandler(t)
	read := do(t, handler, http.MethodGet, path, nil)
	requireStatus(t, read, http.StatusOK)
	require.Equal(t, "Saved note", lo.FromPtr(decodeJSON[core.MediaItem](t, read).Notes))

	retried := doJSON(t, handler, http.MethodPatch, path, edit)
	requireStatus(t, retried, http.StatusOK)
	cold.InvalidateCache()
	read = do(t, handler, http.MethodGet, path, nil)
	requireStatus(t, read, http.StatusOK)
	item := decodeJSON[core.MediaItem](t, read)
	require.Equal(t, "Ended", lo.FromPtr(item.Status))
	require.Equal(t, "Personal synopsis", lo.FromPtr(item.Synopsis))
	require.Equal(t, uint32(3), lo.FromPtr(item.TotalUnits))
	require.Equal(t, "Saved note", lo.FromPtr(item.Notes))
}
