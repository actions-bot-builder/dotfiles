package watchlist

import (
	"context"
	"encoding/json/v2"
	"errors"
	"fmt"
	"net/http"
	"os"
	"path/filepath"
	"strings"
	"sync"
	"testing"
	"time"

	app "github.com/actions-bot-builder/dotfiles/watchlistd/app"
	catalogue "github.com/actions-bot-builder/dotfiles/watchlistd/catalogue"
	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	storage "github.com/actions-bot-builder/dotfiles/watchlistd/storage"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
	"github.com/actions-bot-builder/dotfiles/watchlistd/internal/config"
	"github.com/samber/lo"
	"github.com/stretchr/testify/require"
)

func TestAPICreateWatchedItemPreservesProvidedCompletionDate(t *testing.T) {
	handler, _, _ := setupTestApp(t)

	watchedAt := time.Date(2000, 1, 1, 0, 0, 0, 0, time.UTC)
	addItem(t, handler, core.CreateItemPayload{
		ID:          "tt1000100",
		Title:       "Old Movie",
		Type:        core.MediaTypeMovie,
		Completed:   ptr(true),
		CompletedAt: &watchedAt,
	})

	item := storage.GetItem("tt1000100")
	require.NotNil(t, item.CompletedAt)
	require.True(t, item.CompletedAt.Equal(watchedAt),
		"create must keep the client-provided completion date")
}

func TestAPICrudLifecycle(t *testing.T) {
	handler, _, _ := setupTestApp(t)

	addItem(t, handler, core.CreateItemPayload{
		ID:       "tt9900002",
		Title:    "Example Novel C: Part Two",
		Type:     core.MediaTypeMovie,
		Notes:    ptr("Must watch in IMAX"),
		Synopsis: ptr("<p>An example traveler joins <b>a helpful friend</b> &amp; a distant community.</p>"),
	})

	list := do(t, handler, http.MethodGet, "/api/items", nil)
	requireStatus(t, list, http.StatusOK)
	require.NotEmpty(t, list.Header().Get("X-Watchlist-Revision"))
	items := decodeJSON[[]core.MediaItem](t, list)
	require.Len(t, items, 1)
	require.Equal(t, "tt9900002", items[0].ID)
	require.Equal(t, "Must watch in IMAX", *items[0].Notes)
	require.Equal(t, "An example traveler joins a helpful friend & a distant community.", *items[0].Synopsis)

	get := do(t, handler, http.MethodGet, "/api/items/tt9900002", nil)
	requireStatus(t, get, http.StatusOK)
	require.Equal(t, "Example Novel C: Part Two", decodeJSON[core.MediaItem](t, get).Title)

	patch := doJSON(t, handler, http.MethodPatch, "/api/items/tt9900002",
		patchRequestBody("api-test-example novel-title", core.PatchItemPayload{Title: new("Example Novel C: Part Two (2024)"), Notes: new("updated")}))
	requireStatus(t, patch, http.StatusOK)
	patched := decodeJSON[core.MediaItem](t, patch)
	require.Equal(t, "Example Novel C: Part Two (2024)", patched.Title)
	require.Equal(t, "updated", *patched.Notes)

	requireStatus(t, doJSON(t, handler, http.MethodPost, "/api/items/tt9900002/progress",
		core.SetProgressPayload{Progress: new(uint32(1)), Completed: new(true)}), http.StatusOK)
	item := storage.GetItem("tt9900002")
	require.Equal(t, uint32(1), *item.Progress)
	require.NotNil(t, item.CompletedAt)

	requireStatus(t, do(t, handler, http.MethodDelete, "/api/items/tt9900002/progress", nil), http.StatusOK)
	item = storage.GetItem("tt9900002")
	require.Nil(t, item.Progress)
	require.Nil(t, item.CompletedAt)

	requireStatus(t, doJSON(t, handler, http.MethodPost, "/api/items/tt9900002/backlog",
		core.UpdateBacklogPayload{Backlog: ptr(true)}), http.StatusOK)
	require.True(t, *storage.GetItem("tt9900002").IsBacklog)
	requireStatus(t, doJSON(t, handler, http.MethodPost, "/api/items/tt9900002/backlog",
		core.UpdateBacklogPayload{Backlog: ptr(false)}), http.StatusOK)
	require.Nil(t, storage.GetItem("tt9900002").IsBacklog)

	requireStatus(t, doJSON(t, handler, http.MethodPost, "/api/items/tt9900002/tags",
		core.UpdateTagsPayload{Tags: []string{"SCI-FI", "DRAMA"}}), http.StatusOK)
	require.Equal(t, []string{"SCI-FI", "DRAMA"}, *storage.GetItem("tt9900002").Tags)

	requireStatus(t, do(t, handler, http.MethodDelete, "/api/items/tt9900002", nil), http.StatusNoContent)
	require.Empty(t, storage.LoadItems())

	trash := do(t, handler, http.MethodGet, "/api/trash", nil)
	requireStatus(t, trash, http.StatusOK)
	trashed := decodeJSON[[]core.MediaItem](t, trash)
	require.Len(t, trashed, 1)
	require.Equal(t, "tt9900002", trashed[0].ID)

	restore := do(t, handler, http.MethodPost, "/api/items/tt9900002/restore", nil)
	requireStatus(t, restore, http.StatusOK)
	restored := decodeJSON[core.MediaItem](t, restore)
	require.Equal(t, "tt9900002", restored.ID)
	require.Nil(t, restored.IsDeleted)
	require.Len(t, storage.LoadItems(), 1)
	require.Empty(t, storage.LoadTrash())
}

func TestAPICreateRequiresTitle(t *testing.T) {
	handler, _, _ := setupTestApp(t)

	recorder := do(t, handler, http.MethodPost, "/api/items",
		strings.NewReader(`{"id":"tt1234567","type":"tv"}`))
	requireStatus(t, recorder, http.StatusBadRequest)
	payload := decodeJSON[watchlistapi.ApiError](t, recorder)
	require.Equal(t, string(core.ApiErrorInvalidTitle), payload.Code)
	require.NotEmpty(t, payload.Message)
	require.Empty(t, storage.LoadItems(), "a rejected request must not be stored")
}

func TestAPIMissingItems(t *testing.T) {
	handler, _, _ := setupTestApp(t)
	addItem(t, handler, core.CreateItemPayload{Type: core.MediaTypeTV, ID: "tt1234567", Title: "Existing"})

	missing := do(t, handler, http.MethodGet, "/api/items/tt9999999", nil)
	requireStatus(t, missing, http.StatusNotFound)
	require.Equal(t, string(core.ApiErrorItemNotFound), decodeJSON[watchlistapi.ApiError](t, missing).Code)

	for _, test := range []struct {
		target  string
		payload any
	}{
		// Notes and tags require their field so an omitted key cannot clear
		// existing data. Send an explicit clear to reach the 404 mapping.
		{"/api/items/tt9999999/notes", map[string]any{"notes": ""}},
		{"/api/items/tt9999999/tags", map[string]any{"tags": []string{}}},
		{"/api/items/tt9999999/progress", map[string]any{}},
		{"/api/items/tt9999999/restore", map[string]any{}},
	} {
		requireStatus(t, doJSON(t, handler, http.MethodPost, test.target, test.payload), http.StatusNotFound)
	}
}

func TestAPIFullyIgnoreAndReadd(t *testing.T) {
	handler, _, _ := setupTestApp(t)
	payload := core.CreateItemPayload{Type: core.MediaTypeTV, ID: "tt1000099", Title: "Re-added After Purge"}
	addItem(t, handler, payload)

	requireStatus(t, do(t, handler, http.MethodPost, "/api/items/tt1000099/fully-ignore", nil), http.StatusOK)
	require.True(t, storage.IsIgnored("tt1000099"))
	require.Nil(t, storage.GetItem("tt1000099"))
	require.Empty(t, storage.LoadItems())
	require.Empty(t, storage.LoadTrash())

	payload.IsIgnored = ptr(false)
	addItem(t, handler, payload)
	require.False(t, storage.IsIgnored("tt1000099"), "explicit is_ignored:false must clear the purge tombstone")
	require.Empty(t, storage.LoadIgnored())

	listed := decodeJSON[[]core.MediaItem](t, do(t, handler, http.MethodGet, "/api/items", nil))
	require.Len(t, listed, 1)
	require.Nil(t, listed[0].IsIgnored)
}

func TestAPIRestoreScenarios(t *testing.T) {
	for _, tc := range []struct {
		name        string
		id          string
		title       string
		ignore      bool
		trash       bool
		wantIgnored bool
	}{
		{"preserves ignored on trashed item", "tt1000091", "Ignored Trashed MediaItem", true, true, true},
		{"active item is idempotent", "tt1000092", "Never Trashed", false, false, false},
		{"active ignored item keeps ignored flag", "tt1000093", "Ignored And Active", true, false, true},
	} {
		t.Run(tc.name, func(t *testing.T) {
			handler, _, _ := setupTestApp(t)
			addItem(t, handler, core.CreateItemPayload{Type: core.MediaTypeTV, ID: tc.id, Title: tc.title})
			if tc.ignore {
				require.True(t, storage.AddIgnored(tc.id))
			}
			if tc.trash {
				require.True(t, storage.DeleteItem(tc.id))
			}

			restored := do(t, handler, http.MethodPost, "/api/items/"+tc.id+"/restore", nil)
			requireStatus(t, restored, http.StatusOK)
			item := decodeJSON[core.MediaItem](t, restored)
			require.Equal(t, tc.id, item.ID)
			require.Nil(t, item.IsDeleted)
			require.Len(t, storage.LoadItems(), 1)
			require.Empty(t, storage.LoadTrash())
			if tc.wantIgnored {
				require.NotNil(t, item.IsIgnored)
				require.True(t, *item.IsIgnored)
			}
		})
	}
}

func TestAPIIgnoredEndpoints(t *testing.T) {
	handler, _, _ := setupTestApp(t)
	require.Empty(t, decodeJSON[[]string](t, do(t, handler, http.MethodGet, "/api/ignored", nil)))

	requireStatus(t, do(t, handler, http.MethodPost, "/api/ignored/tt26545992", nil), http.StatusOK)
	require.True(t, storage.IsIgnored("tt26545992"))
	require.Equal(t, []string{"tt26545992"}, decodeJSON[[]string](t, do(t, handler, http.MethodGet, "/api/ignored", nil)))

	requireStatus(t, do(t, handler, http.MethodDelete, "/api/ignored/tt26545992", nil), http.StatusNoContent)
	require.False(t, storage.IsIgnored("tt26545992"))
}

func TestAPITrashOrderingAndReadd(t *testing.T) {
	handler, _, _ := setupTestApp(t)
	for _, id := range []string{"tt2000001", "tt2000002", "tt2000003"} {
		addItem(t, handler, core.CreateItemPayload{Type: core.MediaTypeTV, ID: id, Title: "Item " + id})
		requireStatus(t, do(t, handler, http.MethodDelete, "/api/items/"+id, nil), http.StatusNoContent)
	}
	require.Len(t, storage.LoadTrash(), 3)

	requireStatus(t, do(t, handler, http.MethodPost, "/api/items/tt2000002/restore", nil), http.StatusOK)
	require.Equal(t, "tt2000002", storage.LoadItems()[0].ID)
	require.Equal(t, []string{"tt2000001", "tt2000003"}, trashIDs())

	for _, id := range []string{"tt2000003", "tt2000001"} {
		requireStatus(t, do(t, handler, http.MethodPost, "/api/items/"+id+"/restore", nil), http.StatusOK)
	}
	require.Empty(t, storage.LoadTrash())

	// Re-adding a trashed item must purge it from the trash instead of duplicating it.
	addItem(t, handler, core.CreateItemPayload{Type: core.MediaTypeTV, ID: "tt2000004", Title: "Original Title"})
	requireStatus(t, do(t, handler, http.MethodDelete, "/api/items/tt2000004", nil), http.StatusNoContent)
	require.Len(t, storage.LoadTrash(), 1)
	addItem(t, handler, core.CreateItemPayload{Type: core.MediaTypeTV, ID: "tt2000004", Title: "Re-added Title"})
	require.Empty(t, storage.LoadTrash())
	require.Equal(t, "Re-added Title", storage.GetItem("tt2000004").Title)
}

func trashIDs() []string {
	items := storage.LoadTrash()
	ids := make([]string, 0, len(items))
	for _, item := range items {
		ids = append(ids, item.ID)
	}
	return ids
}

func TestAPIIDCaseInsensitive(t *testing.T) {
	handler, _, _ := setupTestApp(t)
	addItem(t, handler, core.CreateItemPayload{Type: core.MediaTypeTV, ID: "TT7788990", Title: "Uppercase"})

	requireStatus(t, doJSON(t, handler, http.MethodPost, "/api/items/tt7788990/notes",
		core.UpdateNotesPayload{Notes: "via lowercase"}), http.StatusOK)
	requireStatus(t, doJSON(t, handler, http.MethodPost, "/api/items/Tt7788990/progress",
		core.SetProgressPayload{Progress: ptr(uint32(1))}), http.StatusOK)

	item := storage.GetItem("tt7788990")
	require.NotNil(t, item)
	require.Equal(t, "tt7788990", item.ID)
	require.Equal(t, "via lowercase", *item.Notes)

	requireStatus(t, do(t, handler, http.MethodDelete, "/api/items/tt7788990", nil), http.StatusNoContent)
	requireStatus(t, do(t, handler, http.MethodPost, "/api/items/TT7788990/restore", nil), http.StatusOK)
	require.Equal(t, "tt7788990", storage.LoadItems()[0].ID)
}

func TestAPIMutationsReportStorageUnavailable(t *testing.T) {
	handler, _, _ := setupTestApp(t)
	tmpDir := t.TempDir()
	require.NoError(t, os.WriteFile(filepath.Join(tmpDir, "watchlist-file"), []byte("not a directory"), 0o600))
	useTestStorage(t, tmpDir)
	core.SetEventStore(nil)

	for _, request := range []struct{ method, target string }{
		{http.MethodPost, "/api/items"},
		{http.MethodDelete, "/api/items/tt1000083"},
		{http.MethodPost, "/api/ignored/tt1000083"},
		{http.MethodDelete, "/api/ignored/tt1000083"},
		{http.MethodPost, "/api/items/tt1000083/fully-ignore"},
	} {
		payload := any(nil)
		if request.method == http.MethodPost && request.target == "/api/items" {
			payload = core.CreateItemPayload{Type: core.MediaTypeTV, ID: "tt1000083", Title: "Storage Error"}
		}
		requireStatus(t, doJSON(t, handler, request.method, request.target, payload), http.StatusInternalServerError)
	}
}

func TestAPIConcurrentRequests(t *testing.T) {
	handler, _, _ := setupTestApp(t)
	const count = 15
	for i := range count {
		addItem(t, handler, core.CreateItemPayload{
			Type:  core.MediaTypeTV,
			ID:    fmt.Sprintf("tt1000085%02d", i),
			Title: fmt.Sprintf("Concurrent MediaItem %d", i),
		})
	}

	var wg sync.WaitGroup
	for i := range count {
		id := fmt.Sprintf("tt1000085%02d", i)
		wg.Add(3)
		go func() {
			defer wg.Done()
			doJSON(t, handler, http.MethodPost, "/api/items/"+id+"/notes", core.UpdateNotesPayload{Notes: "thread safe"})
		}()
		go func() {
			defer wg.Done()
			doJSON(t, handler, http.MethodPost, "/api/items/"+id+"/tags", core.UpdateTagsPayload{Tags: []string{"FAST", "RACE"}})
		}()
		go func() {
			defer wg.Done()
			do(t, handler, http.MethodGet, "/api/items", nil)
		}()
	}
	wg.Wait()
	require.Len(t, storage.LoadItems(), count)
}

func TestAPIFailedManualRefreshStaysEligibleForRetry(t *testing.T) {
	handler, _, _ := setupTestApp(t)
	storage.SaveItem(core.MediaItem{ID: "tt1000080", Title: "Manual Retry", TvmazeID: ptr(uint64(321)), Status: ptr(string(core.MediaStatusRunning))})
	stubHTTPClient(t, func(*http.Request) *http.Response {
		return jsonResponse(http.StatusServiceUnavailable, `{}`)
	})

	recorder := do(t, handler, http.MethodPost, "/api/items/tt1000080/refresh", nil)
	requireStatus(t, recorder, http.StatusOK)
	_, checked := core.GetItemLastChecked("tt1000080")
	require.False(t, checked, "failed manual refreshes must remain eligible for retry")
}

func TestCheckAllShowsSingleFlight(t *testing.T) {
	_, _, repoPath := setupTestApp(t)
	storage.SaveItem(core.MediaItem{ID: "tt1000081", Title: "Single Flight", TvmazeID: ptr(uint64(123))})

	requestStarted := make(chan struct{})
	releaseRequest := make(chan struct{})
	var mu sync.Mutex
	requests := 0
	stubHTTPClient(t, func(req *http.Request) *http.Response {
		if req.URL.Host != "api.tvmaze.com" {
			return jsonResponse(http.StatusOK, `{}`)
		}
		mu.Lock()
		requests++
		first := requests == 1
		mu.Unlock()
		if first {
			close(requestStarted)
			<-releaseRequest
		}
		return jsonResponse(http.StatusOK, `{"id":123,"status":"Running"}`)
	})

	firstDone := make(chan struct{})
	go func() {
		catalogue.CheckAllShows(context.Background(), repoPath, core.TriggerUpdatesPayload{Force: ptr(true)})
		close(firstDone)
	}()
	select {
	case <-requestStarted:
	case <-time.After(5 * time.Second):
		t.Fatal("first TVMaze scan did not reach its request")
	}

	second := make(chan int, 1)
	go func() {
		second <- catalogue.CheckAllShows(context.Background(), repoPath, core.TriggerUpdatesPayload{Force: ptr(true)})
	}()
	select {
	case updated := <-second:
		require.Zero(t, updated, "overlapping trigger should be skipped")
	case <-time.After(5 * time.Second):
		t.Fatal("overlapping trigger blocked instead of being skipped")
	}
	close(releaseRequest)

	select {
	case <-firstDone:
	case <-time.After(5 * time.Second):
		t.Fatal("first TVMaze scan did not finish")
	}
	mu.Lock()
	defer mu.Unlock()
	require.Equal(t, 1, requests)
	require.False(t, catalogue.IsCheckAllRunning.Load())
}

func TestAPICreateWatchedTVFetchesTotalUnits(t *testing.T) {
	handler, _, _ := setupTestApp(t)
	stubHTTPClient(t, func(req *http.Request) *http.Response {
		switch {
		case strings.Contains(req.URL.String(), "lookup"):
			return jsonResponse(http.StatusOK, `{"id": 1399}`)
		case strings.Contains(req.URL.String(), "shows/1399"):
			return jsonResponse(http.StatusOK, `{
				"id": 1399,
				"status": "Ended",
				"genres": ["Drama"],
				"_embedded": {"seasons": [
					{"number": 1, "premiereDate": "2011-04-17"},
					{"number": 8, "premiereDate": "2019-04-14"}
				]}
			}`)
		default:
			return jsonResponse(http.StatusNotFound, `{}`)
		}
	})

	addItem(t, handler, core.CreateItemPayload{
		ID: "tt7000006", Title: "Example Series B", Type: core.MediaTypeTV, Completed: ptr(true),
	})
	core.WaitForWatchlistBackgroundJobs()

	item := storage.GetItem("tt7000006")
	require.NotNil(t, item.TotalUnits)
	require.Equal(t, uint32(8), *item.TotalUnits)
	require.Equal(t, uint32(8), *item.Progress,
		"watching a new show without a season must advance to the fetched latest season")
}

func TestAPIMovieRefreshPreservesConcurrentEdits(t *testing.T) {
	store := setupEventStoreTest(t)

	storage.SaveItem(core.MediaItem{
		ID: "tt1234569", Title: "Original Title", Type: core.MediaTypeMovie,
		Notes: ptr("Original notes"), Tags: &[]string{"ORIGINAL"},
	})
	originalLookup := catalogue.MovieMetadataLookup
	t.Cleanup(func() { catalogue.MovieMetadataLookup = originalLookup })
	catalogue.MovieMetadataLookup = func(context.Context, string) (catalogue.MovieMetadata, error) {
		_, patchErr := storage.PatchItemWithOperationID("tt1234569", core.PatchItemPayload{
			Title: ptr("Edited During Refresh"),
			Notes: ptr("Edited notes"),
			Tags:  &[]string{"EDITED"},
		}, "movie-refresh-concurrent-edit")
		require.NoError(t, patchErr)
		return catalogue.MovieMetadata{Synopsis: "Fresh movie synopsis"}, nil
	}

	handler := newTestHandler(t)
	recorder := do(t, handler, http.MethodPost, "/api/items/tt1234569/refresh", nil)
	requireStatus(t, recorder, http.StatusOK)

	store.InvalidateCache()
	refreshed := storage.GetItem("tt1234569")
	require.Equal(t, "Edited During Refresh", refreshed.Title, "concurrent title edit must survive the refresh")
	require.Equal(t, "Edited notes", *refreshed.Notes, "concurrent notes edit must survive the refresh")
	require.Equal(t, []string{"EDITED"}, *refreshed.Tags, "concurrent tag edit must survive the refresh")
	require.Equal(t, "Fresh movie synopsis", *refreshed.Synopsis)
}

// An item that has been watched already carries a derived metadata entry, and
// every load lays that entry over the journal. A journal-only provider write such
// as the OMDb synopsis refresh must therefore reach the entry too.
// A refresh racing a delete answers with the delete's outcome. The lookup finds
// its synopsis, the save finds no row, and a 500 there would make the client
// report an error for a title the user just erased.
func TestAPIMovieRefreshAfterConcurrentDeleteIsNotFound(t *testing.T) {
	setupEventStoreTest(t)
	storage.SaveItem(core.MediaItem{ID: "tt1234570", Title: "Deleted During Refresh", Type: core.MediaTypeMovie})

	originalLookup := catalogue.MovieMetadataLookup
	t.Cleanup(func() { catalogue.MovieMetadataLookup = originalLookup })
	catalogue.MovieMetadataLookup = func(context.Context, string) (catalogue.MovieMetadata, error) {
		require.True(t, storage.FullyIgnoreItem("tt1234570"))
		return catalogue.MovieMetadata{Synopsis: "Synopsis nobody will read"}, nil
	}

	recorder := do(t, newTestHandler(t), http.MethodPost, "/api/items/tt1234570/refresh", nil)
	requireStatus(t, recorder, http.StatusNotFound)
	var body struct {
		Code string `json:"code"`
	}
	require.NoError(t, json.Unmarshal(recorder.Body.Bytes(), &body))
	require.Equal(t, string(core.ApiErrorItemNotFound), body.Code)
	require.Nil(t, storage.GetItem("tt1234570"))
}

func TestMovieSynopsisRefreshSurvivesADerivedMetadataReload(t *testing.T) {
	store := setupEventStoreTest(t)
	storage.SaveItem(core.MediaItem{ID: "tt9200040", Title: "Watched Movie", Type: core.MediaTypeMovie,
		Synopsis: ptr("Old synopsis")})
	require.NoError(t, storage.SetProgress("tt9200040", core.SetProgressPayload{Completed: ptr(true)}))

	originalLookup := catalogue.MovieMetadataLookup
	t.Cleanup(func() { catalogue.MovieMetadataLookup = originalLookup })
	catalogue.MovieMetadataLookup = func(context.Context, string) (catalogue.MovieMetadata, error) {
		return catalogue.MovieMetadata{Synopsis: "Fresh movie synopsis"}, nil
	}

	requireStatus(t, do(t, newTestHandler(t), http.MethodPost, "/api/items/tt9200040/refresh", nil), http.StatusOK)
	require.Equal(t, "Fresh movie synopsis", lo.FromPtr(storage.GetItem("tt9200040").Synopsis))

	store.InvalidateCache()
	require.Equal(t, "Fresh movie synopsis", lo.FromPtr(storage.GetItem("tt9200040").Synopsis),
		"the refreshed synopsis must survive a reload of the derived metadata")
}

func TestAPIMovieSynopsisRefreshRunsForFollower(t *testing.T) {
	store := setupEventStoreTest(t)

	storage.SaveItem(core.MediaItem{ID: "tt1234567", Title: "Example Movie", Type: core.MediaTypeMovie})
	originalLookup := catalogue.MovieMetadataLookup
	t.Cleanup(func() { catalogue.MovieMetadataLookup = originalLookup })
	catalogue.MovieMetadataLookup = func(context.Context, string) (catalogue.MovieMetadata, error) {
		return catalogue.MovieMetadata{Synopsis: "Fetched by the master"}, nil
	}

	handler := newTestHandler(t)
	requireStatus(t, do(t, handler, http.MethodPost, "/api/items/tt1234567/refresh", nil), http.StatusOK)
	require.Equal(t, "Fetched by the master", *storage.GetItem("tt1234567").Synopsis)

	events, err := store.Load(context.Background())
	require.NoError(t, err)
	require.Len(t, events, 2)
}

// A movie's only provider pass is the OMDb refresh, so its genres must arrive there.
func TestAPIMovieRefreshDerivesTagsFromProviderGenres(t *testing.T) {
	store := setupEventStoreTest(t)
	storage.SaveItem(core.MediaItem{
		ID: "tt9100001", Title: "Genre Movie", Type: core.MediaTypeMovie,
		Tags: &[]string{"MINE"},
	})

	originalLookup := catalogue.MovieMetadataLookup
	t.Cleanup(func() { catalogue.MovieMetadataLookup = originalLookup })
	catalogue.MovieMetadataLookup = func(context.Context, string) (catalogue.MovieMetadata, error) {
		return catalogue.MovieMetadata{Synopsis: "Spice and sand.", Genres: []string{"Action", "Drama"}}, nil
	}

	requireStatus(t, do(t, newTestHandler(t), http.MethodPost, "/api/items/tt9100001/refresh", nil), http.StatusOK)

	item := storage.GetItem("tt9100001")
	require.Equal(t, []string{"Action", "Drama"}, lo.FromPtr(item.Genres))
	require.Equal(t, []string{"MINE", "ACTION", "DRAMA"}, lo.FromPtr(item.Tags),
		"provider genres must become tags next to the user's own")

	store.InvalidateCache()
	require.Equal(t, []string{"MINE", "ACTION", "DRAMA"}, lo.FromPtr(storage.GetItem("tt9100001").Tags),
		"the derived tags must survive a reload")
}

// An answer that omits the genre list says nothing about the stored one.
func TestAPIMovieRefreshWithoutGenresKeepsStoredTags(t *testing.T) {
	store := setupEventStoreTest(t)
	storage.SaveItem(core.MediaItem{
		ID: "tt9100002", Title: "Stored Movie", Type: core.MediaTypeMovie,
		Genres: &[]string{"Comedy"}, Tags: &[]string{"COMEDY"},
	})

	originalLookup := catalogue.MovieMetadataLookup
	t.Cleanup(func() { catalogue.MovieMetadataLookup = originalLookup })
	catalogue.MovieMetadataLookup = func(context.Context, string) (catalogue.MovieMetadata, error) {
		return catalogue.MovieMetadata{Synopsis: "Only a plot."}, nil
	}

	requireStatus(t, do(t, newTestHandler(t), http.MethodPost, "/api/items/tt9100002/refresh", nil), http.StatusOK)

	store.InvalidateCache()
	item := storage.GetItem("tt9100002")
	require.Equal(t, []string{"Comedy"}, lo.FromPtr(item.Genres), "blank answer must not clear genres")
	require.Equal(t, []string{"COMEDY"}, lo.FromPtr(item.Tags))
}

func newTestHandlerForRepo(t *testing.T, repoPath string) http.Handler {
	t.Helper()
	cfg := &config.Settings{}
	cfg.DotfilesWatcher.RepoPath = repoPath
	handler := newValidatedWatchlistHandler(t, cfg)
	return handler
}

func newTestHandler(t *testing.T) http.Handler {
	t.Helper()
	return newTestHandlerForRepo(t, t.TempDir())
}

func TestAPIItemExposesUpdatedAt(t *testing.T) {
	changed := time.Date(2026, 11, 5, 10, 0, 0, 0, time.UTC)
	converted := app.ApiItem(core.MediaItem{
		ID: "tt7200001", Type: core.MediaTypeTV, Title: "Change Tracking",
		AddedAt: changed, UpdatedAt: &changed,
	})
	require.NotNil(t, converted.UpdatedAt, "the API model must carry the item's change time")
	require.True(t, converted.UpdatedAt.Equal(changed))
}

func TestAPIPatchTrackNextSeason(t *testing.T) {
	handler, _, _ := setupTestApp(t)
	addItem(t, handler, core.CreateItemPayload{Type: core.MediaTypeTV, ID: "tt1000099", Title: "Tracked Series"})
	require.Nil(t, storage.GetItem("tt1000099").TrackNextSeason, "the flag is absent until it is turned on")

	requireStatus(t, doJSON(t, handler, http.MethodPatch, "/api/items/tt1000099",
		patchRequestBody("track-next-season-on", core.PatchItemPayload{TrackNextSeason: ptr(true)})), http.StatusOK)
	item := storage.GetItem("tt1000099")
	require.NotNil(t, item.TrackNextSeason)
	require.True(t, *item.TrackNextSeason)

	served := decodeJSON[map[string]any](t,
		doJSON(t, handler, http.MethodGet, "/api/items/tt1000099", nil))
	require.Equal(t, true, served["track_next_season"], "the flag must reach clients on the wire")

	requireStatus(t, doJSON(t, handler, http.MethodPatch, "/api/items/tt1000099",
		patchRequestBody("track-next-season-off", core.PatchItemPayload{TrackNextSeason: ptr(false)})), http.StatusOK)
	require.Nil(t, storage.GetItem("tt1000099").TrackNextSeason, "turning it off must store absence, not false")

	// A later unrelated patch must not resurrect the flag.
	requireStatus(t, doJSON(t, handler, http.MethodPatch, "/api/items/tt1000099",
		patchRequestBody("track-next-season-unrelated", core.PatchItemPayload{Notes: ptr("just notes")})), http.StatusOK)
	require.Nil(t, storage.GetItem("tt1000099").TrackNextSeason)
}

func TestAPIPatchStorageFailureIsRetryableServerError(t *testing.T) {
	handler, _, _ := setupTestApp(t)
	addItem(t, handler, core.CreateItemPayload{ID: "tt1000100", Title: "Patch persistence", Type: core.MediaTypeMovie})

	store, ok := core.CurrentEventStore().(*storage.JSONLStore)
	require.True(t, ok)
	core.SetEventStore(&patchFailureStore{JSONLStore: store, appendErr: errors.New("disk unavailable")})

	failed := doJSON(t, handler, http.MethodPatch, "/api/items/tt1000100",
		patchRequestBody("patch-storage-failure", core.PatchItemPayload{Notes: ptr("keep this edit")}))
	requireStatus(t, failed, http.StatusInternalServerError)
	require.Equal(t, string(core.ApiErrorItemSaveFailed), decodeJSON[watchlistapi.ServerError](t, failed).Code)

	// The prepared transaction is deliberately retained until the event store
	// recovers. Restore the real store so the next request rolls it forward before
	// this unrelated invalid patch is checked.
	core.SetEventStore(store)
	invalid := doJSON(t, handler, http.MethodPatch, "/api/items/tt1000100",
		patchRequestBody("patch-invalid-title", core.PatchItemPayload{Title: ptr("  ")}))
	requireStatus(t, invalid, http.StatusBadRequest)
}

func TestAPIAnimeEndpoints(t *testing.T) {
	handler, _, _ := setupTestApp(t)
	stubDefaultAniListEndpoint(t, func(op string, _ uint64, _ string) (int, string) {
		switch op {
		case "SearchAnime":
			return 0, `{"data":{"Page":{"media":[{"id":930154,"idMal":930529,"siteUrl":"https://anilist.co/anime/930154","title":{"romaji":"Example Series F","english":"Example Series F"}}]}}}`
		case "SearchReadingMedia":
			return 0, `{"data":{"Page":{"media":[{"id":930013,"format":"MANGA","status":"RELEASING","chapters":376,"volumes":42,"genres":["Fantasy"],"description":"An example traveler","title":{"romaji":"Example Novel X","english":"Example Novel X"},"coverImage":{"large":"https://img.test/example-novel-x.jpg"},"startDate":{"year":1989,"month":8,"day":25}}]}}}`
		default:
			return 0, `{}`
		}
	})

	searchRec := do(t, handler, http.MethodGet, "/api/anime/search?q=Example%20Series%20F", nil)
	requireStatus(t, searchRec, http.StatusOK)
	var animeList []watchlistapi.AnimeSearchResult
	require.NoError(t, json.Unmarshal(searchRec.Body.Bytes(), &animeList))
	require.Len(t, animeList, 1)
	require.Equal(t, int64(930154), animeList[0].Id)

	readingRec := do(t, handler, http.MethodGet, "/api/reading/search?q=Example%20Novel%20X&format=manga", nil)
	requireStatus(t, readingRec, http.StatusOK)
	var readingList []watchlistapi.ReadingSearchResult
	require.NoError(t, json.Unmarshal(readingRec.Body.Bytes(), &readingList))
	require.Len(t, readingList, 1)
	require.Equal(t, "al:manga:930013", readingList[0].Id)
}
