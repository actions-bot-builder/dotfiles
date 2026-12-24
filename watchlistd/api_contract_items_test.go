package watchlist

import (
	"context"
	"net/http"
	"testing"

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	storage "github.com/actions-bot-builder/dotfiles/watchlistd/storage"
	"github.com/stretchr/testify/require"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
)

// These tests exercise the generated client against the real generated
// router. They intentionally avoid daemon internals so a regression in the
// OpenAPI document, handler wiring, or wire mapping fails at the HTTP layer.
func TestGeneratedClientMetadataMutations(t *testing.T) {
	client := newContractClient(t)
	ctx := context.Background()

	title := "The Left Hand of Darkness"
	creator := "Ursula K. Le Guin"
	cover := "https://example.test/cover.jpg"
	tags := []string{"sci-fi", "classic"}
	genres := []string{"Science Fiction"}
	progress := int64(25)
	total := int64(300)
	unit := "pages"
	created, err := client.CreateItemWithResponse(ctx, watchlistapi.CreateItemJSONRequestBody{
		Id: "ol:OL123W", Type: watchlistapi.CreateItemInputTypeBook,
		Title: &title, Creator: &creator, CoverUrl: &cover, Tags: &tags,
		Genres: &genres, Progress: &progress, TotalUnits: &total, UnitName: &unit,
	})
	require.NoError(t, err)
	require.Equal(t, http.StatusCreated, created.StatusCode())

	updatedTitle := "The Left Hand of Darkness (Anniversary Edition)"
	status := "Reading"
	synopsis := "A lone envoy visits a world without fixed gender."
	newTags := []string{"sci-fi", "favourite"}
	patch, err := client.PatchItemWithResponse(ctx, "ol:OL123W", watchlistapi.PatchItemJSONRequestBody{
		OperationId: "contract-metadata-patch", Title: &updatedTitle, Status: &status, Synopsis: &synopsis, Tags: &newTags,
	})
	require.NoError(t, err)
	require.Equal(t, http.StatusOK, patch.StatusCode())
	require.Equal(t, updatedTitle, patch.JSON200.Title)
	require.Equal(t, status, *patch.JSON200.Status)
	require.Equal(t, newTags, *patch.JSON200.Tags)

	notes := "Reread before the adaptation"
	notesResponse, err := client.UpdateNotesWithResponse(ctx, "ol:OL123W", watchlistapi.UpdateNotesJSONRequestBody{Notes: notes})
	require.NoError(t, err)
	require.Equal(t, http.StatusOK, notesResponse.StatusCode())

	tagResponse, err := client.UpdateTagsWithResponse(ctx, "ol:OL123W", watchlistapi.UpdateTagsJSONRequestBody{Tags: newTags})
	require.NoError(t, err)
	require.Equal(t, http.StatusOK, tagResponse.StatusCode())

	backlog := true
	backlogResponse, err := client.SetBacklogWithResponse(ctx, "ol:OL123W", watchlistapi.SetBacklogJSONRequestBody{Backlog: backlog})
	require.NoError(t, err)
	require.Equal(t, http.StatusOK, backlogResponse.StatusCode())

	get, err := client.GetItemWithResponse(ctx, "ol:OL123W")
	require.NoError(t, err)
	require.Equal(t, http.StatusOK, get.StatusCode())
	require.Equal(t, notes, *get.JSON200.Notes)
	require.Equal(t, newTags, *get.JSON200.Tags)
	require.True(t, *get.JSON200.IsBacklog)
	require.Equal(t, int64(25), *get.JSON200.Progress)
	require.Equal(t, int64(300), *get.JSON200.TotalUnits)
	require.Equal(t, "pages", *get.JSON200.UnitName)

	purge, err := client.FullyIgnoreItemWithResponse(ctx, "ol:OL123W")
	require.NoError(t, err)
	require.Equal(t, http.StatusOK, purge.StatusCode())

	missing, err := client.GetItemWithResponse(ctx, "ol:OL123W")
	require.NoError(t, err)
	require.Equal(t, http.StatusNotFound, missing.StatusCode())

	ignored, err := client.GetIgnoredListWithResponse(ctx)
	require.NoError(t, err)
	// The storage layer normalizes provider ids, so the ignored registry
	// exposes the canonical lowercase form even when callers use mixed case.
	require.Contains(t, *ignored.JSON200, "ol:ol123w")
}

func TestGeneratedClientListFiltersAndTrash(t *testing.T) {
	client := newContractClient(t)
	ctx := context.Background()

	for _, item := range []struct {
		id, title string
		kind      watchlistapi.CreateItemInputType
	}{
		{"tt3000001", "Movie", watchlistapi.CreateItemInputTypeMovie},
		{"tt3000002", "Show", watchlistapi.CreateItemInputTypeTv},
		{"igdb:3000003", "Game", watchlistapi.CreateItemInputTypeGame},
	} {
		title := item.title
		created, err := client.CreateItemWithResponse(ctx, watchlistapi.CreateItemJSONRequestBody{
			Id: item.id, Type: item.kind, Title: &title,
		})
		require.NoError(t, err)
		require.Equal(t, http.StatusCreated, created.StatusCode())
	}

	all := mustList(t, client)
	require.Len(t, *all.JSON200, 3)

	movies, err := client.ListItemsWithResponse(ctx, &watchlistapi.ListItemsParams{
		Type: ptr(watchlistapi.ListItemsParamsTypeMovie),
	})
	require.NoError(t, err)
	require.Len(t, *movies.JSON200, 1)
	require.Equal(t, "tt3000001", (*movies.JSON200)[0].Id)

	deleted, err := client.DeleteItemWithResponse(ctx, "igdb:3000003")
	require.NoError(t, err)
	require.Equal(t, http.StatusNoContent, deleted.StatusCode())

	// A repeated delete is not a successful transition: the item is in trash.
	repeated, err := client.DeleteItemWithResponse(ctx, "igdb:3000003")
	require.NoError(t, err)
	require.Equal(t, http.StatusNotFound, repeated.StatusCode())
	require.NotNil(t, repeated.JSON404)

	active := mustList(t, client)
	require.Len(t, *active.JSON200, 2)

	includeTrash := true
	withTrash, err := client.ListItemsWithResponse(ctx, &watchlistapi.ListItemsParams{IncludeTrash: &includeTrash})
	require.NoError(t, err)
	require.Len(t, *withTrash.JSON200, 3)

	trash, err := client.ListTrashWithResponse(ctx)
	require.NoError(t, err)
	require.Len(t, *trash.JSON200, 1)
	require.Equal(t, "igdb:3000003", (*trash.JSON200)[0].Id)

	restored, err := client.RestoreItemWithResponse(ctx, "igdb:3000003")
	require.NoError(t, err)
	require.Equal(t, http.StatusOK, restored.StatusCode())
	require.Equal(t, "igdb:3000003", restored.JSON200.Id)

	require.Len(t, *mustList(t, client).JSON200, 3)
}

func TestGeneratedClientMetadataClearsRequireExplicitPayload(t *testing.T) {
	client, baseURL := newContractServer(t)
	ctx := context.Background()

	title := "Data Loss Guard"
	notes := "never lose me"
	tags := []string{"keep"}
	created, err := client.CreateItemWithResponse(ctx, watchlistapi.CreateItemJSONRequestBody{
		Id: "tt4000001", Type: watchlistapi.CreateItemInputTypeMovie, Title: &title,
	})
	require.NoError(t, err)
	require.Equal(t, http.StatusCreated, created.StatusCode())
	_, err = client.UpdateNotesWithResponse(ctx, "tt4000001", watchlistapi.UpdateNotesJSONRequestBody{Notes: notes})
	require.NoError(t, err)
	_, err = client.UpdateTagsWithResponse(ctx, "tt4000001", watchlistapi.UpdateTagsJSONRequestBody{Tags: tags})
	require.NoError(t, err)

	for _, payload := range []struct{ path, body string }{
		{"/api/items/tt4000001/notes", `{}`},
		{"/api/items/tt4000001/notes", `{"notes":null}`},
		{"/api/items/tt4000001/tags", `{}`},
		{"/api/items/tt4000001/tags", `{"tags":null}`},
	} {
		response, apiError := rawPostJSON(t, baseURL+payload.path, payload.body)
		require.Equal(t, http.StatusBadRequest, response.StatusCode, "%s %s", payload.path, payload.body)
		require.Equal(t, string(core.ApiErrorSchemaValidationFailed), apiError.Code)
	}

	get, err := client.GetItemWithResponse(ctx, "tt4000001")
	require.NoError(t, err)
	require.Equal(t, notes, *get.JSON200.Notes)
	require.Equal(t, tags, *get.JSON200.Tags)

	clearedNotes, err := client.UpdateNotesWithResponse(ctx, "tt4000001", watchlistapi.UpdateNotesJSONRequestBody{Notes: ""})
	require.NoError(t, err)
	require.Equal(t, http.StatusOK, clearedNotes.StatusCode())
	clearedTags, err := client.UpdateTagsWithResponse(ctx, "tt4000001", watchlistapi.UpdateTagsJSONRequestBody{Tags: []string{}})
	require.NoError(t, err)
	require.Equal(t, http.StatusOK, clearedTags.StatusCode())

	get, err = client.GetItemWithResponse(ctx, "tt4000001")
	require.NoError(t, err)
	require.Nil(t, get.JSON200.Notes, "explicit \"\" clear is stored as no notes")
	require.NotNil(t, get.JSON200.Tags)
	require.Empty(t, *get.JSON200.Tags, "explicit [] clear is stored as no tags")
}

// mymedia edits tags through PATCH, so an explicit empty list there has to clear
// them like the dedicated endpoint does. The Qt client used to drop the field
// when the list was empty, which made "remove every tag" a silent no-op.
func TestGeneratedClientPatchClearsAllTagsAndKeepsTheRest(t *testing.T) {
	client := newContractClient(t)
	ctx := context.Background()

	title := "Patch clears tags"
	progress := int64(4)
	created, err := client.CreateItemWithResponse(ctx, watchlistapi.CreateItemJSONRequestBody{
		Id: "tt4000002", Type: watchlistapi.CreateItemInputTypeMovie, Title: &title, Progress: &progress,
	})
	require.NoError(t, err)
	require.Equal(t, http.StatusCreated, created.StatusCode())
	_, err = client.UpdateNotesWithResponse(ctx, "tt4000002", watchlistapi.UpdateNotesJSONRequestBody{
		Notes: "keep my note",
	})
	require.NoError(t, err)
	_, err = client.UpdateTagsWithResponse(ctx, "tt4000002", watchlistapi.UpdateTagsJSONRequestBody{
		Tags: []string{"KEEP", "DROP"},
	})
	require.NoError(t, err)

	empty := []string{}
	patched, err := client.PatchItemWithResponse(ctx, "tt4000002", watchlistapi.PatchItemJSONRequestBody{
		OperationId: "clear-tags-patch", Tags: &empty,
	})
	require.NoError(t, err)
	require.Equal(t, http.StatusOK, patched.StatusCode())
	require.NotNil(t, patched.JSON200.Tags)
	require.Empty(t, *patched.JSON200.Tags)

	// Replay from the journal, not the cached state: the clear is an edit that
	// has to survive a daemon restart.
	store, ok := core.CurrentEventStore().(*storage.JSONLStore)
	require.True(t, ok)
	store.InvalidateCache()
	reloaded := storage.GetItem("tt4000002")
	require.NotNil(t, reloaded)
	require.NotNil(t, reloaded.Tags)
	require.Empty(t, *reloaded.Tags, "a reload must not resurrect the cleared tags")
	require.Equal(t, "keep my note", *reloaded.Notes, "clearing tags must not touch notes")
	require.Equal(t, uint32(4), *reloaded.Progress)
}

func TestGeneratedClientAcceptsNamespacedIDs(t *testing.T) {
	client := newContractClient(t)
	ctx := context.Background()

	for _, item := range []struct {
		id, title string
		kind      watchlistapi.CreateItemInputType
	}{
		{"ol:OL17076470W", "Example Book", watchlistapi.CreateItemInputTypeBook},
		{"al:manga:9930013", "Example Novel X", watchlistapi.CreateItemInputTypeManga},
		{"al:novel:900001", "Example Novel A", watchlistapi.CreateItemInputTypeNovel},
		{"igdb:990001", "Example Game B", watchlistapi.CreateItemInputTypeGame},
	} {
		response, err := client.CreateItemWithResponse(ctx, watchlistapi.CreateItemJSONRequestBody{
			Id: item.id, Type: item.kind, Title: &item.title,
		})
		require.NoError(t, err)
		require.Equal(t, http.StatusCreated, response.StatusCode(), item.id)
	}

	require.Len(t, *mustList(t, client).JSON200, 4)
	games, err := client.ListItemsWithResponse(ctx, &watchlistapi.ListItemsParams{
		Type: ptr(watchlistapi.ListItemsParamsTypeGame),
	})
	require.NoError(t, err)
	require.Len(t, *games.JSON200, 1)
	require.Equal(t, "igdb:990001", (*games.JSON200)[0].Id)
}
