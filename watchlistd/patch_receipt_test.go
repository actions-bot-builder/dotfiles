package watchlist

import (
	"encoding/json/jsontext"
	"net/http"
	"os"
	"path/filepath"
	"testing"

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	storage "github.com/actions-bot-builder/dotfiles/watchlistd/storage"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
	"github.com/samber/lo"
	"github.com/stretchr/testify/require"
)

func TestPatchRetryKeepsNewerEditsAndRejectsReusedIDs(t *testing.T) {
	handler, _, _ := setupTestApp(t)
	const firstID, secondID = "tt9200001", "tt9200002"
	const path, another = "/api/items/" + firstID, "/api/items/" + secondID
	const operation = "original"
	addItem(t, handler, core.CreateItemPayload{ID: firstID, Type: core.MediaTypeBook, Title: "First item"})
	addItem(t, handler, core.CreateItemPayload{ID: secondID, Type: core.MediaTypeBook, Title: "Second item"})

	original := doJSON(t, handler, http.MethodPatch, path,
		patchRequestBody(operation, core.PatchItemPayload{Notes: ptr("  first edit  ")}))
	requireStatus(t, original, http.StatusOK)
	require.Equal(t, "first edit", lo.FromPtr(decodeJSON[core.MediaItem](t, original).Notes))
	newer := doJSON(t, handler, http.MethodPatch, path,
		patchRequestBody("newer", core.PatchItemPayload{Notes: ptr("newer edit")}))
	requireStatus(t, newer, http.StatusOK)

	retry := doJSON(t, handler, http.MethodPatch, path,
		patchRequestBody(" "+operation+" ", core.PatchItemPayload{Notes: ptr("first edit")}))
	requireStatus(t, retry, http.StatusOK)
	require.Equal(t, "newer edit", lo.FromPtr(decodeJSON[core.MediaItem](t, retry).Notes))

	changed := doJSON(t, handler, http.MethodPatch, path,
		patchRequestBody(operation, core.PatchItemPayload{Notes: ptr("different payload")}))
	requireStatus(t, changed, http.StatusConflict)
	require.Equal(t, string(core.ApiErrorOperationIDReused), decodeJSON[watchlistapi.ApiError](t, changed).Code)

	wrongItem := doJSON(t, handler, http.MethodPatch, another,
		patchRequestBody(operation, core.PatchItemPayload{Notes: ptr("first edit")}))
	requireStatus(t, wrongItem, http.StatusConflict)
	require.Nil(t, decodeJSON[core.MediaItem](t, do(t, handler, http.MethodGet, another, nil)).Notes)
	require.Equal(t, "newer edit", lo.FromPtr(decodeJSON[core.MediaItem](t, do(t, handler, http.MethodGet, path, nil)).Notes))
}

func TestPatchReceiptsDistinguishAnOmittedFieldFromAnExplicitClear(t *testing.T) {
	handler, _, _ := setupTestApp(t)
	const id, operation = "tt9200011", "rename"
	const path = "/api/items/" + id
	addItem(t, handler, core.CreateItemPayload{
		ID: id, Type: core.MediaTypeBook, Title: "Original", Notes: ptr("Keep this note"),
	})
	edit := doJSON(t, handler, http.MethodPatch, path,
		patchRequestBody(operation, core.PatchItemPayload{Title: ptr("Renamed")}))
	requireStatus(t, edit, http.StatusOK)
	require.Equal(t, "Keep this note", lo.FromPtr(decodeJSON[core.MediaItem](t, edit).Notes))

	reused := doJSON(t, handler, http.MethodPatch, path,
		patchRequestBody(operation, core.PatchItemPayload{Title: ptr("Renamed"), Notes: ptr("")}))
	requireStatus(t, reused, http.StatusConflict)
	require.Equal(t, "Keep this note", lo.FromPtr(decodeJSON[core.MediaItem](t, do(t, handler, http.MethodGet, path, nil)).Notes))

	cleared := doJSON(t, handler, http.MethodPatch, path,
		patchRequestBody("clear-notes", core.PatchItemPayload{Notes: ptr("")}))
	requireStatus(t, cleared, http.StatusOK)
	item := decodeJSON[core.MediaItem](t, cleared)
	require.Nil(t, item.Notes)
	require.Equal(t, "Renamed", item.Title)
}

func TestPatchRetryOfLegacyClearRequiresJournalEvidence(t *testing.T) {
	store := setupEventStoreTest(t)
	const id = "tt9200022"
	const path = "/api/items/" + id
	const cleared, ambiguous = "legacy-cleared-note", "legacy-no-delta"
	// Old daemons hashed the empty patch object when notes was cleared.
	const legacyReceipt = "3677a86fedf16ce1b2956f299bfff3ab33e1fcec91e7e4cdb4b4bc1fef333f8e"
	storage.SaveItem(core.MediaItem{ID: id, Type: core.MediaTypeBook, Title: "Legacy receipt", Notes: ptr("Previous note")})
	_, err := store.Append(t.Context(), core.Event{
		Type: core.EventItemUpsert, ItemID: id, OperationID: cleared, Fingerprint: legacyReceipt,
		Payload: core.ItemUpsertPayload(jsontext.Value(`{"notes":null}`), true),
	})
	require.NoError(t, err)
	_, err = store.Append(t.Context(), core.Event{
		Type: core.EventPatchReceipt, ItemID: id, OperationID: ambiguous, Fingerprint: legacyReceipt,
		Payload: core.EventPayloadData{},
	})
	require.NoError(t, err)
	require.Nil(t, storage.GetItem(id).Notes)
	_, err = storage.PatchItemWithOperationID(id, core.PatchItemPayload{Notes: ptr("New note")}, "newer-note")
	require.NoError(t, err)

	handler := newTestHandler(t)
	clearNotes := core.PatchItemPayload{Notes: ptr("")}
	response := doJSON(t, handler, http.MethodPatch, path, patchRequestBody(cleared, clearNotes))
	requireStatus(t, response, http.StatusOK)
	require.Equal(t, "New note", lo.FromPtr(decodeJSON[core.MediaItem](t, response).Notes))

	response = doJSON(t, handler, http.MethodPatch, path, patchRequestBody(ambiguous, clearNotes))
	requireStatus(t, response, http.StatusConflict)
	require.Equal(t, "New note", lo.FromPtr(storage.GetItem(id).Notes))
}

func TestPatchRetryAfterFailoverKeepsSharedEditsAndAppliesLocalFieldsOnce(t *testing.T) {
	store := setupEventStoreTest(t)
	root := store.RootDir
	const id, operation = "tt9200002", "original-edit"
	const path = "/api/items/" + id
	storage.SaveItem(core.MediaItem{ID: id, Type: core.MediaTypeTV, Title: "Suppression", Tags: ptr([]string{"Drama"})})
	providerItem := core.MediaItem{ID: id, Genres: ptr([]string{"Drama"})}
	require.True(t, storage.UpdateItemTVMazeMetadata(core.MediaItem{ID: id}, providerItem))
	sidecar := filepath.Join(root, storage.DerivedMetadataFilename)
	staleMetadata, err := os.ReadFile(sidecar)
	require.NoError(t, err)
	original := core.PatchItemPayload{
		Notes: ptr("first edit"), Tags: ptr([]string{"Personal"}), Collection: ptr("First shelf"),
	}
	_, err = storage.PatchItemWithOperationID(id, original, operation)
	require.NoError(t, err)
	_, err = storage.PatchItemWithOperationID(id, core.PatchItemPayload{Notes: ptr("newer shared edit")}, "newer-shared-edit")
	require.NoError(t, err)

	compacted, err := store.Compact(t.Context(), true, 1)
	require.NoError(t, err)
	require.True(t, compacted)

	// Host B starts with the replicated journal and snapshot, an old provider
	// sidecar, and its own machine-local state.
	require.NoError(t, os.WriteFile(sidecar, staleMetadata, 0o600))
	hostB, err := storage.NewJSONLStore(root, "node-b")
	require.NoError(t, err)
	storage.SetStorageConfig(&core.StorageConfig{BaseDir: root, StateDir: filepath.Join(t.TempDir(), "host-b-state"), Store: hostB})
	handler := newTestHandler(t)
	beforeRetry := do(t, handler, http.MethodGet, path, nil)
	requireStatus(t, beforeRetry, http.StatusOK)
	require.Nil(t, decodeJSON[core.MediaItem](t, beforeRetry).Collection)

	_, err = storage.PatchItemWithOperationID(id, original, operation)
	require.NoError(t, err)
	afterRetry := do(t, handler, http.MethodGet, path, nil)
	requireStatus(t, afterRetry, http.StatusOK)
	item := decodeJSON[core.MediaItem](t, afterRetry)
	require.Equal(t, "newer shared edit", lo.FromPtr(item.Notes))
	require.Equal(t, "First shelf", lo.FromPtr(item.Collection))

	_, err = storage.PatchItemWithOperationID(id, core.PatchItemPayload{Collection: ptr("Host B shelf")}, "newer-local-edit")
	require.NoError(t, err)
	_, err = storage.PatchItemWithOperationID(id, original, operation)
	require.NoError(t, err)
	require.True(t, storage.UpdateItemTVMazeMetadata(core.MediaItem{ID: id}, providerItem))

	afterRefresh := do(t, handler, http.MethodGet, path, nil)
	requireStatus(t, afterRefresh, http.StatusOK)
	item = decodeJSON[core.MediaItem](t, afterRefresh)
	require.Equal(t, "Host B shelf", lo.FromPtr(item.Collection))
	require.Equal(t, "newer shared edit", lo.FromPtr(item.Notes))
	require.Equal(t, []string{"Personal"}, lo.FromPtr(item.Tags))
}
