package watchlist

import (
	"errors"
	"math"
	"net/http"
	"strings"
	"testing"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
	"github.com/samber/lo"
	"github.com/stretchr/testify/require"
)

func TestPatchRejectsInvalidRequestsWithoutChangingTheItem(t *testing.T) {
	handler, _, _ := setupTestApp(t)
	const id, titleOperation = "tt9200010", "edit-title"
	const path = "/api/items/" + id
	addItem(t, handler, CreateItemPayload{
		ID: id, Type: MediaTypeBook, Title: "Original", Notes: ptr("Keep this note"),
	})

	notes := PatchItemPayload{Notes: ptr("should not apply")}
	tests := []struct {
		name string
		body any
	}{
		{"missing operation ID", notes},
		{"blank operation ID", patchRequestBody(" ", notes)},
		{"long operation ID", patchRequestBody(strings.Repeat("a", patchOperationIDMaxRunes+1), notes)},
		{"blank title", patchRequestBody(titleOperation, PatchItemPayload{Title: ptr(" "), Notes: notes.Notes})},
		{"negative progress", watchlistapi.PatchItemInput{
			OperationId: "edit-progress", Progress: ptr(int64(-1)), Notes: notes.Notes,
		}},
		{"total units would overflow", watchlistapi.PatchItemInput{
			OperationId: "edit-total", TotalUnits: ptr(int64(math.MaxUint32) + 1), Notes: notes.Notes,
		}},
	}
	for _, test := range tests {
		t.Run(test.name, func(t *testing.T) {
			response := doJSON(t, handler, http.MethodPatch, path, test.body)
			requireStatus(t, response, http.StatusBadRequest)
			response = do(t, handler, http.MethodGet, path, nil)
			requireStatus(t, response, http.StatusOK)
			item := decodeJSON[MediaItem](t, response)
			require.Equal(t, "Original", item.Title)
			require.Equal(t, "Keep this note", lo.FromPtr(item.Notes))
			require.Nil(t, item.Progress)
			require.Nil(t, item.TotalUnits)
		})
	}

	response := doJSON(t, handler, http.MethodPatch, path,
		patchRequestBody(titleOperation, PatchItemPayload{Title: ptr("Valid edit")}))
	requireStatus(t, response, http.StatusOK)
	require.Equal(t, "Valid edit", decodeJSON[MediaItem](t, response).Title)

	longestID := strings.Repeat("é", patchOperationIDMaxRunes)
	response = doJSON(t, handler, http.MethodPatch, path,
		patchRequestBody(longestID, PatchItemPayload{Notes: ptr("Long operation accepted")}))
	requireStatus(t, response, http.StatusOK)
	require.Equal(t, "Long operation accepted", lo.FromPtr(decodeJSON[MediaItem](t, response).Notes))
}

func TestPatchValidatesDirectCalls(t *testing.T) {
	setupEventStoreTest(t)
	const id = "tt9200018"
	SaveItem(MediaItem{ID: id, Title: "Original"})

	_, err := PatchItemWithOperationID(id, PatchItemPayload{Notes: ptr("bad edit")}, " ")
	require.ErrorIs(t, err, errInvalidOperationID)
	const invalidUTF8 = "\xff"
	_, err = PatchItemWithOperationID(id, PatchItemPayload{Notes: ptr("bad edit")}, invalidUTF8)
	require.ErrorIs(t, err, errInvalidOperationID)
	_, err = PatchItemWithOperationID("invalid/id", PatchItemPayload{}, "valid-operation")
	require.ErrorIs(t, err, errInvalidItemPatch)
	_, err = PatchItemWithOperationID(id, PatchItemPayload{Title: ptr(" "), Notes: ptr("bad edit")}, "valid-operation")
	require.ErrorIs(t, err, errInvalidItemPatch)
	require.Equal(t, "Original", GetItem(id).Title)
	require.Nil(t, GetItem(id).Notes)

	item, err := PatchItemWithOperationID(" TT9200018 ", PatchItemPayload{Notes: ptr("accepted")}, " "+strings.Repeat("é", patchOperationIDMaxRunes)+" ")
	require.NoError(t, err)
	require.Equal(t, "accepted", lo.FromPtr(item.Notes))
}

func TestPatchItemReadFailureIsRetryable(t *testing.T) {
	store := setupEventStoreTest(t)
	const id = "tt9200019"
	const path = "/api/items/" + id
	SaveItem(MediaItem{ID: id, Type: MediaTypeBook, Title: "Read failure"})
	handler := newTestHandler(t)
	edit := patchRequestBody("edit-through-read-failure", PatchItemPayload{Notes: ptr("accepted")})

	SetEventStore(&patchFailureStore{JSONLStore: store, loadItemErr: errors.New("item read unavailable")})
	failed := doJSON(t, handler, http.MethodPatch, path, edit)
	requireStatus(t, failed, http.StatusInternalServerError)

	SetEventStore(store)
	retried := doJSON(t, handler, http.MethodPatch, path, edit)
	requireStatus(t, retried, http.StatusOK)
	require.Equal(t, "accepted", lo.FromPtr(decodeJSON[MediaItem](t, retried).Notes))
}

func TestPatchProgressZeroClearsTheCompletionMark(t *testing.T) {
	store := setupEventStoreTest(t)
	const id = "tt9200012"
	addItem(t, newTestHandler(t), CreateItemPayload{
		ID: id, Type: MediaTypeTV, Title: "Patched Back",
		TotalUnits: ptr(uint32(5)), Completed: ptr(true),
	})
	require.True(t, GetItem(id).IsCompleted())

	patched, err := PatchItemWithOperationID(id, PatchItemPayload{Progress: ptr(uint32(0))}, "reset-progress")
	require.NoError(t, err)
	require.False(t, patched.IsCompleted())

	store.InvalidateCache()
	reloaded := GetItem(id)
	require.Nil(t, reloaded.Progress)
	require.Nil(t, reloaded.CompletedAt)
	require.Equal(t, uint32(5), lo.FromPtr(reloaded.TotalUnits))
}
