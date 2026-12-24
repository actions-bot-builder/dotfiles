package watchlist

import (
	"bytes"
	"context"
	"errors"
	"fmt"
	"net/http"
	"net/http/httptest"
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
	"github.com/samber/lo"
	"github.com/stretchr/testify/require"
)

func TestAPIUpdateSemantics(t *testing.T) {
	handler, _, _ := setupTestApp(t)
	addItem(t, handler, core.CreateItemPayload{
		Type: core.MediaTypeTV, ID: "tt1000088", Title: "Original Title", Notes: ptr("Initial note"),
	})
	addedAt := storage.GetItem("tt1000088").AddedAt

	requireStatus(t, doJSON(t, handler, http.MethodPost, "/api/items", core.CreateItemPayload{
		Type: core.MediaTypeTV, ID: "tt1000088", Progress: ptr(uint32(3)),
	}), http.StatusCreated)
	item := storage.GetItem("tt1000088")
	require.Equal(t, "Original Title", item.Title, "an update without a title must keep it")
	require.Equal(t, uint32(3), *item.Progress)
	require.Equal(t, addedAt, item.AddedAt)

	requireStatus(t, doJSON(t, handler, http.MethodPost, "/api/items/tt1000088/progress",
		core.SetProgressPayload{Progress: ptr(uint32(0))}), http.StatusOK)
	item = storage.GetItem("tt1000088")
	require.Nil(t, item.Progress, "progress zero must unwatch the item")
	require.Nil(t, item.CompletedAt)

	requireStatus(t, doJSON(t, handler, http.MethodPost, "/api/items",
		core.CreateItemPayload{Type: core.MediaTypeTV, ID: "tt1000088", Notes: ptr("   ")}), http.StatusCreated)
	require.Nil(t, storage.GetItem("tt1000088").Notes, "whitespace-only notes must clear the field")

	requireStatus(t, doJSON(t, handler, http.MethodPost, "/api/items/tt1000088/notes",
		core.UpdateNotesPayload{Notes: "Written by the notes endpoint"}), http.StatusOK)
	requireStatus(t, doJSON(t, handler, http.MethodPost, "/api/items/tt1000088/notes",
		core.UpdateNotesPayload{Notes: "   "}), http.StatusOK)
	require.Nil(t, storage.GetItem("tt1000088").Notes)
}

// A progress write that fails on disk is not a missing item. Clients keep a 4xx
// edit only while it never reached the daemon, so answering 404 made the change
// get forgotten instead of retried.
func TestAPIProgressWriteFailureIsRetryable(t *testing.T) {
	handler, _, _ := setupTestApp(t)
	addItem(t, handler, core.CreateItemPayload{
		Type: core.MediaTypeTV, ID: "tt1000090", Title: "Progress write failure", Progress: ptr(uint32(1)),
	})
	store := core.CurrentEventStore().(*storage.JSONLStore)
	core.SetEventStore(&patchFailureStore{JSONLStore: store, appendErr: errors.New("injected append failure")})
	t.Cleanup(func() { core.SetEventStore(store) })

	writes := []struct {
		name    string
		method  string
		target  string
		payload any
	}{
		{"set", http.MethodPost, "/api/items/tt1000090/progress", core.SetProgressPayload{Progress: ptr(uint32(3))}},
		{"clear", http.MethodDelete, "/api/items/tt1000090/progress", nil},
	}
	for _, write := range writes {
		t.Run(write.name, func(t *testing.T) {
			recorder := doJSON(t, handler, write.method, write.target, write.payload)
			requireStatus(t, recorder, http.StatusInternalServerError)
			require.Equal(t, string(core.ApiErrorItemSaveFailed), decodeJSON[watchlistapi.ApiError](t, recorder).Code)
			require.Equal(t, uint32(1), *storage.GetItem("tt1000090").Progress,
				"a failed write must not change the stored progress")
		})
	}

	require.Zero(t, store.SkippedEventCount())
	// A missing item stays a definitive 404 even while writes fail.
	requireStatus(t, doJSON(t, handler, http.MethodPost, "/api/items/tt1000091/progress",
		core.SetProgressPayload{Progress: ptr(uint32(1))}), http.StatusNotFound)
}

// Every write that fails on disk has to answer 5xx. A 4xx tells the client the
// edit itself was refused, and it drops the change instead of retrying it.
func TestAPIItemWritesReportStorageFailuresAsRetryable(t *testing.T) {
	handler, _, _ := setupTestApp(t)
	addItem(t, handler, core.CreateItemPayload{Type: core.MediaTypeTV, ID: "tt1000094", Title: "Item writes"})
	store := core.CurrentEventStore().(*storage.JSONLStore)
	core.SetEventStore(&patchFailureStore{JSONLStore: store, appendErr: errors.New("injected append failure")})
	t.Cleanup(func() { core.SetEventStore(store) })
	before := core.CloneMediaItem(*storage.GetItem("tt1000094"))

	writes := []struct {
		name    string
		target  string
		payload any
	}{
		{"notes", "/api/items/tt1000094/notes", core.UpdateNotesPayload{Notes: "must not stick"}},
		{"tags", "/api/items/tt1000094/tags", core.UpdateTagsPayload{Tags: []string{"MUSTNOT"}}},
		{"backlog", "/api/items/tt1000094/backlog", core.UpdateBacklogPayload{Backlog: ptr(true)}},
	}
	for _, write := range writes {
		t.Run(write.name, func(t *testing.T) {
			recorder := doJSON(t, handler, http.MethodPost, write.target, write.payload)
			requireStatus(t, recorder, http.StatusInternalServerError)
			require.Equal(t, string(core.ApiErrorItemSaveFailed), decodeJSON[watchlistapi.ApiError](t, recorder).Code)
			require.Equal(t, before, *storage.GetItem("tt1000094"), "a refused write must leave the item untouched")
		})
	}

	requireStatus(t, doJSON(t, handler, http.MethodPost, "/api/items/tt1000095/notes",
		core.UpdateNotesPayload{Notes: "missing"}), http.StatusNotFound)
}

// A restore that could not be journalled is not an item that was never in the
// trash: the row is still there and the client has to retry the same request.
func TestAPIRestoreFailureIsRetryable(t *testing.T) {
	handler, _, _ := setupTestApp(t)
	addItem(t, handler, core.CreateItemPayload{Type: core.MediaTypeTV, ID: "tt1000096", Title: "Restore failure"})
	requireStatus(t, do(t, handler, http.MethodDelete, "/api/items/tt1000096", nil), http.StatusNoContent)

	store := core.CurrentEventStore().(*storage.JSONLStore)
	core.SetEventStore(&patchFailureStore{JSONLStore: store, appendErr: errors.New("injected append failure")})
	t.Cleanup(func() { core.SetEventStore(store) })

	recorder := do(t, handler, http.MethodPost, "/api/items/tt1000096/restore", nil)
	requireStatus(t, recorder, http.StatusInternalServerError)
	require.Equal(t, string(core.ApiErrorItemRestoreFailed), decodeJSON[watchlistapi.ApiError](t, recorder).Code)
	require.Len(t, storage.LoadTrash(), 1, "a refused restore must leave the item in the trash")

	requireStatus(t, do(t, handler, http.MethodPost, "/api/items/tt1000097/restore", nil), http.StatusNotFound)

	core.SetEventStore(store)
	requireStatus(t, do(t, handler, http.MethodPost, "/api/items/tt1000096/restore", nil), http.StatusOK)
	require.NotNil(t, storage.GetItem("tt1000096"))
	require.Empty(t, storage.LoadTrash())
}

func TestAPITagsStayEmptyArrayWhenCleared(t *testing.T) {
	handler, _, _ := setupTestApp(t)
	addItem(t, handler, core.CreateItemPayload{
		Type: core.MediaTypeTV, ID: "tt1111111", Title: "Tagged", Tags: &[]string{"DRAMA"},
	})

	clears := []struct {
		name    string
		method  string
		target  string
		payload any
	}{
		{"tags endpoint", http.MethodPost, "/api/items/tt1111111/tags", core.UpdateTagsPayload{Tags: []string{}}},
		{"patch endpoint", http.MethodPatch, "/api/items/tt1111111", patchRequestBody("contract-test-patch", core.PatchItemPayload{Tags: &[]string{}})},
	}
	for _, clear := range clears {
		t.Run(clear.name, func(t *testing.T) {
			requireStatus(t, doJSON(t, handler, clear.method, clear.target, clear.payload), http.StatusOK)
			read := do(t, handler, http.MethodGet, "/api/items/tt1111111", nil)
			requireStatus(t, read, http.StatusOK)
			require.NotContains(t, read.Body.String(), `"tags":null`)
			item := decodeJSON[core.MediaItem](t, read)
			require.NotNil(t, item.Tags)
			require.Empty(t, *item.Tags)
		})
	}
}

// An upsert of a provider-owned field is journaled alone, but the derived sidecar
// is laid over the journal on every load, so it has to be mirrored as well.
func TestAPIUpsertOfAProviderFieldSurvivesADerivedMetadataReload(t *testing.T) {
	store := setupEventStoreTest(t)
	storage.SaveItem(core.MediaItem{ID: "tt1000089", Type: core.MediaTypeTV, Title: "Upserted Seasons",
		TotalUnits: ptr(uint32(2))})
	require.True(t, storage.UpdateItemTVMazeMetadata(core.MediaItem{ID: "tt1000089"},
		core.MediaItem{ID: "tt1000089", TotalUnits: ptr(uint32(2)), Status: ptr(string(core.MediaStatusRunning))}))

	ok, _ := storage.AddOrUpdateItemWithRefresh(context.Background(), core.CreateItemPayload{
		ID: "tt1000089", Type: core.MediaTypeTV, TotalUnits: ptr(uint32(3)),
	}, false)
	require.True(t, ok)
	require.Equal(t, uint32(3), *storage.GetItem("tt1000089").TotalUnits)

	store.InvalidateCache()
	require.Equal(t, uint32(3), lo.FromPtr(storage.GetItem("tt1000089").TotalUnits),
		"the upsert must survive a reload of the derived metadata")
}

func TestAPIUpdateNotesAndTagsRejectOmittedField(t *testing.T) {
	handler, _, _ := setupTestApp(t)
	notes := "keep these notes"
	tags := []string{"KEEP"}
	addItem(t, handler, core.CreateItemPayload{
		Type: core.MediaTypeTV, ID: "tt1111112", Title: "Protected",
		Notes: &notes, Tags: &tags,
	})

	// An omitted field used to marshal as a zero value and silently clear
	// data. The contract now requires the key; only an explicit empty value
	// is a clear.
	requireStatus(t, do(t, handler, http.MethodPost, "/api/items/tt1111112/notes", strings.NewReader(`{}`)), http.StatusBadRequest)
	require.Equal(t, notes, *storage.GetItem("tt1111112").Notes, "a rejected notes update must not clear stored notes")

	requireStatus(t, do(t, handler, http.MethodPost, "/api/items/tt1111112/tags", strings.NewReader(`{}`)), http.StatusBadRequest)
	require.Equal(t, tags, *storage.GetItem("tt1111112").Tags, "a rejected tags update must not clear stored tags")

	requireStatus(t, do(t, handler, http.MethodPost, "/api/items/tt1111112/notes", strings.NewReader(`{"notes":""}`)), http.StatusOK)
	require.Nil(t, storage.GetItem("tt1111112").Notes)
	requireStatus(t, do(t, handler, http.MethodPost, "/api/items/tt1111112/tags", strings.NewReader(`{"tags":[]}`)), http.StatusOK)
	clearedTags := storage.GetItem("tt1111112").Tags
	require.NotNil(t, clearedTags)
	require.Empty(t, *clearedTags)
}

func TestAPIEmptyCollectionsAreJSONArrays(t *testing.T) {
	handler, _, _ := setupTestApp(t)
	for _, endpoint := range []string{"/api/items", "/api/trash", "/api/ignored", "/api/custom-order"} {
		t.Run(endpoint, func(t *testing.T) {
			recorder := do(t, handler, http.MethodGet, endpoint, nil)
			requireStatus(t, recorder, http.StatusOK)
			require.JSONEq(t, `[]`, recorder.Body.String())
		})
	}
}

func TestHealthReportsBackgroundJobsAndPersistentFailures(t *testing.T) {
	setupEventStoreTest(t)
	var health core.BackgroundHealth
	health.Fail(core.JobTVMaze, fmt.Errorf("tvmaze: provider returned 500"))
	health.Fail(core.JobTVMaze, fmt.Errorf("tvmaze: provider returned 500"))
	health.Fail(core.JobAniList, fmt.Errorf("anilist: relations fetch failed"))
	health.Fail(core.JobLocalAvailability,
		fmt.Errorf("marked media folder %q is unavailable: 23 published items would disappear", "/media/Books"))

	server := &app.WatchlistServer{Health: &health}
	response, err := server.GetHealth(context.Background(), watchlistapi.GetHealthRequestObject{})
	require.NoError(t, err)
	healthResponse, ok := response.(watchlistapi.GetHealth200JSONResponse)
	require.True(t, ok)
	require.Equal(t, string(core.BackgroundStatusDegraded), healthResponse.Status)
	require.NotNil(t, healthResponse.Jobs)

	byName := make(map[core.BackgroundJob]watchlistapi.HealthJob)
	for _, job := range *healthResponse.Jobs {
		byName[core.BackgroundJob(job.Name)] = job
	}

	require.Equal(t, string(core.BackgroundStatusOK), byName[core.JobCalendar].Status)
	require.Equal(t, string(core.BackgroundStatusRetrying), byName[core.JobAniList].Status)
	require.Equal(t, int64(1), *byName[core.JobAniList].ConsecutiveFailures)
	require.Equal(t, string(core.BackgroundStatusFailing), byName[core.JobTVMaze].Status)
	require.Equal(t, int64(2), *byName[core.JobTVMaze].ConsecutiveFailures)
	require.NotNil(t, byName[core.JobTVMaze].Message)
	require.Contains(t, *byName[core.JobTVMaze].Message, "500")
	require.NotNil(t, byName[core.JobTVMaze].FailingSince)
	require.Equal(t, string(core.BackgroundStatusFailing), byName[core.JobLocalAvailability].Status)
	require.Equal(t, int64(1), *byName[core.JobLocalAvailability].ConsecutiveFailures)
	require.Contains(t, *byName[core.JobLocalAvailability].Message, "23 published items")
}

func TestVersionPublishesTheContractRevision(t *testing.T) {
	handler, _, _ := setupTestApp(t)
	withContractRevision(t, "sha256:contract-for-this-build")

	recorder := do(t, handler, http.MethodGet, "/version", nil)
	requireStatus(t, recorder, http.StatusOK)
	payload := decodeJSON[struct {
		Version          string `json:"version"`
		ContractRevision string `json:"contract_revision"`
	}](t, recorder)
	require.Equal(t, "sha256:contract-for-this-build", payload.ContractRevision)

	// An unstamped build must not claim a revision it was not built for: a
	// client would either block on a lie or trust a marker that means nothing.
	withContractRevision(t, "unknown")
	recorder = do(t, handler, http.MethodGet, "/version", nil)
	requireStatus(t, recorder, http.StatusOK)
	payload = decodeJSON[struct {
		Version          string `json:"version"`
		ContractRevision string `json:"contract_revision"`
	}](t, recorder)
	require.Empty(t, payload.ContractRevision)
}

func TestAPIMetadataEndpoints(t *testing.T) {
	handler, _, _ := setupTestApp(t)

	version := do(t, handler, http.MethodGet, "/version", nil)
	requireStatus(t, version, http.StatusOK)
	require.Contains(t, decodeJSON[map[string]string](t, version), "version")

	for _, endpoint := range []string{"/api/ping", "/api/health"} {
		recorder := do(t, handler, http.MethodGet, endpoint, nil)
		requireStatus(t, recorder, http.StatusOK)
		require.Equal(t, string(core.BackgroundStatusOK), decodeJSON[struct {
			Status string `json:"status"`
		}](t, recorder).Status)
	}

	revision := do(t, handler, http.MethodGet, "/api/revision", nil)
	requireStatus(t, revision, http.StatusOK)
	payload := decodeJSON[struct {
		Revision string `json:"revision"`
	}](t, revision)
	core.WaitForWatchlistBackgroundJobs()
	current, err := storage.GetRevision()
	require.NoError(t, err)
	require.Equal(t, current, payload.Revision)
}

func TestAPIEventsStreamsInitialRevision(t *testing.T) {
	handler, _, _ := setupTestApp(t)
	ctx, cancel := context.WithCancel(context.Background())
	cancel()

	recorder := httptest.NewRecorder()
	handler.ServeHTTP(recorder, newTestRequest(http.MethodGet, "/api/events", nil).WithContext(ctx))
	require.Equal(t, "text/event-stream", recorder.Header().Get("Content-Type"))
	require.Equal(t, http.StatusOK, recorder.Code)
	require.Contains(t, recorder.Body.String(), "event: state\ndata: {\"revision\":")
}

func TestEventHubCoalescesChangeNotifications(t *testing.T) {
	hub := core.NewEventHub()
	subscription := hub.Subscribe()
	hub.Broadcast()
	hub.Broadcast()
	<-subscription
	select {
	case <-subscription:
		t.Fatal("change notifications should coalesce")
	default:
	}
	hub.Unsubscribe(subscription)
	hub.Unsubscribe(subscription)
}

func TestEventBackedListIncludesItsRevision(t *testing.T) {
	setupEventStoreTest(t)
	storage.SaveItem(core.MediaItem{ID: "tt1234567", Title: "Revisioned show"})

	recorder := do(t, newTestHandler(t), http.MethodGet, "/api/items", nil)
	requireStatus(t, recorder, http.StatusOK)
	revision, err := storage.GetRevision()
	require.NoError(t, err)
	require.Equal(t, revision, recorder.Header().Get("X-Watchlist-Revision"))
}

func TestAPIWatchedMutationsRegenerateCalendar(t *testing.T) {
	handler, baseDir, _ := setupTestApp(t)
	storage.SaveItem(core.MediaItem{ID: "tt1000077", Title: "Calendar Watched", NextReleaseDate: ptr("2099-01-02")})
	calendarPath := filepath.Join(baseDir, "media.ics")

	requireStatus(t, doJSON(t, handler, http.MethodPost, "/api/items/tt1000077/progress",
		core.SetProgressPayload{Progress: ptr(uint32(1))}), http.StatusOK)
	require.FileExists(t, calendarPath)

	require.NoError(t, os.Remove(calendarPath))
	requireStatus(t, do(t, handler, http.MethodDelete, "/api/items/tt1000077/progress", nil), http.StatusOK)
	require.FileExists(t, calendarPath)
}

func TestAPITVRefreshKeepsTagsClearedDuringRequest(t *testing.T) {
	store := setupEventStoreTest(t)

	storage.SaveItem(core.MediaItem{
		ID: "tt1234570", Title: "Tagged MediaItem", Type: core.MediaTypeTV,
		TvmazeID: ptr(uint64(9911)), Tags: &[]string{"ORIGINAL"},
	})
	stubHTTPClient(t, func(*http.Request) *http.Response {
		require.NoError(t, storage.UpdateTags("tt1234570", core.UpdateTagsPayload{Tags: []string{}}))
		cleared := storage.GetItem("tt1234570")
		require.True(t, cleared.Tags == nil || len(*cleared.Tags) == 0)
		return jsonResponse(http.StatusOK, `{
			"id": 9911,
			"status": "Ended",
			"_embedded": {"seasons": [
				{"number": 1, "premiereDate": "2020-01-01", "endDate": "2020-03-01"}
			]}
		}`)
	})

	handler := newTestHandler(t)
	recorder := do(t, handler, http.MethodPost, "/api/items/tt1234570/refresh", nil)
	requireStatus(t, recorder, http.StatusOK)

	response := decodeJSON[core.MediaItem](t, recorder)
	require.Equal(t, string(core.MediaStatusEnded), *response.Status, "refresh must have run")
	require.Nil(t, response.Tags, "the refresh response must not resurrect cleared tags")

	store.InvalidateCache()
	require.Nil(t, storage.GetItem("tt1234570").Tags, "a concurrent tag clear must survive the TVMaze refresh")
}

func TestAPICalendarSyncEndpoint(t *testing.T) {
	t.Run("synced", func(t *testing.T) {
		useTestStorage(t, t.TempDir())
		disableCalendarGistForTest(t)
		storage.SaveItem(core.MediaItem{ID: "tt1000094", Title: "Calendar Sync", NextReleaseDate: ptr("2026-11-01")})

		recorder := do(t, newTestHandlerForRepo(t, t.TempDir()), http.MethodPost, "/api/calendar/sync", nil)
		requireStatus(t, recorder, http.StatusOK)
		require.Equal(t, string(app.CalendarSyncStatusSynced), decodeJSON[watchlistapi.StatusInfo](t, recorder).Status)
		require.Contains(t, readCalendarFile(t), "Calendar Sync")
	})

	t.Run("deferred", func(t *testing.T) {
		useTestStorage(t, t.TempDir())
		t.Setenv("GH_TOKEN", "test-token")
		repoPath := t.TempDir()
		catalogue.ScheduleCalendarSyncAfterMutation(repoPath)

		recorder := do(t, newTestHandlerForRepo(t, repoPath), http.MethodPost, "/api/calendar/sync", nil)
		requireStatus(t, recorder, http.StatusAccepted)
		require.Equal(t, string(app.CalendarSyncStatusDeferred), decodeJSON[watchlistapi.StatusInfo](t, recorder).Status)
	})

	// A second request while one is publishing is answered as skipped instead of
	// queuing another publish behind the first.
	t.Run("skipped", func(t *testing.T) {
		useTestStorage(t, t.TempDir())
		require.True(t, catalogue.IsCalendarSyncRequestRunning.CompareAndSwap(false, true),
			"the test needs a sync already running")
		t.Cleanup(func() { catalogue.IsCalendarSyncRequestRunning.Store(false) })

		recorder := do(t, newTestHandlerForRepo(t, t.TempDir()), http.MethodPost, "/api/calendar/sync", nil)
		requireStatus(t, recorder, http.StatusAccepted)
		require.Equal(t, string(app.CalendarSyncStatusSkipped), decodeJSON[watchlistapi.StatusInfo](t, recorder).Status)
	})
}

// The contract declares these responses as arrays, so an empty collection must
// encode as [] rather than null: a client decoding into a list treats null as
// a missing or invalid response.
//
// TestEmptyCollectionsEncodeAsArrays caught /api/anime/recommendations returning
// the zero response value (a nil slice) when it had no id to look up.
func TestEmptyCollectionsEncodeAsArrays(t *testing.T) {
	handler, _, _ := setupTestApp(t)
	for _, target := range []string{
		"/api/items",
		"/api/trash",
		"/api/related-items",
		"/api/hidden",
		"/api/ignored",
		"/api/custom-order",
		"/api/anime/watch-orders",
		"/api/lan/peers",
		// Without an id or title there is nothing to recommend, so the handler
		// answers before it reaches AniList.
		"/api/anime/recommendations",
	} {
		recorder := do(t, handler, http.MethodGet, target, nil)
		requireStatus(t, recorder, http.StatusOK)
		require.Equal(t, "[]", strings.TrimSpace(recorder.Body.String()), "%s", target)
	}

	// Playlists is the one collection wrapped in an object.
	recorder := do(t, handler, http.MethodGet, "/api/playlists", nil)
	requireStatus(t, recorder, http.StatusOK)
	require.JSONEq(t, `{"playlists":[]}`, recorder.Body.String())
}

// sseWriter is a ResponseWriter a streaming handler can block on: every Flush
// signals the test, and a snapshot reads the frames written so far without
// racing the handler's goroutine.
type sseWriter struct {
	header http.Header
	body   bytes.Buffer
	mu     sync.Mutex
	status int
	// writeErr makes every Write fail, as a closed connection would.
	writeErr error
	// flushed is buffered so the handler never blocks when a test stops reading.
	flushed chan struct{}
}

func newSSEWriter() *sseWriter {
	return &sseWriter{header: http.Header{}, flushed: make(chan struct{}, 16)}
}

func (w *sseWriter) Header() http.Header { return w.header }

func (w *sseWriter) WriteHeader(status int) { w.status = status }

func (w *sseWriter) Write(p []byte) (int, error) {
	w.mu.Lock()
	defer w.mu.Unlock()
	if w.writeErr != nil {
		return 0, w.writeErr
	}
	return w.body.Write(p)
}

func (w *sseWriter) Flush() {
	select {
	case w.flushed <- struct{}{}:
	default:
	}
}

func (w *sseWriter) String() string {
	w.mu.Lock()
	defer w.mu.Unlock()
	return w.body.String()
}

func waitForSSEFlush(t *testing.T, w *sseWriter) {
	t.Helper()
	select {
	case <-w.flushed:
	case <-time.After(2 * time.Second):
		t.Fatalf("the stream never flushed; body so far: %q", w.String())
	}
}

// plainWriter implements only the ResponseWriter surface, so the handler cannot
// stream through it and has to say so.
type plainWriter struct {
	header http.Header
	body   bytes.Buffer
	status int
}

func (w *plainWriter) Header() http.Header         { return w.header }
func (w *plainWriter) Write(p []byte) (int, error) { return w.body.Write(p) }
func (w *plainWriter) WriteHeader(status int)      { w.status = status }

func TestServeWatchlistEventsRejectsANonFlushingWriter(t *testing.T) {
	writer := &plainWriter{header: http.Header{}}
	app.ServeWatchlistEvents(context.Background(), writer, httptest.NewRequest(http.MethodGet, "/api/events", nil))

	require.Equal(t, http.StatusInternalServerError, writer.status)
	require.Contains(t, writer.body.String(), string(core.ApiErrorSseUnavailable))
	require.NotContains(t, writer.header.Get("Content-Type"), "text/event-stream",
		"a refused stream must not answer as one")
}

// The stream belongs to the client, not to the daemon: an open connection keeps
// the handler running and the client's own cancellation is what ends it.
func TestServeWatchlistEventsStopsWhenTheClientDisconnects(t *testing.T) {
	setupEventStoreTest(t)
	storage.SaveItem(core.MediaItem{ID: "tt7100001", Title: "Streamed"})

	requestCtx, disconnect := context.WithCancel(context.Background())
	writer := newSSEWriter()
	request := httptest.NewRequest(http.MethodGet, "/api/events", nil).WithContext(requestCtx)
	done := make(chan struct{})
	go func() {
		app.ServeWatchlistEvents(context.Background(), writer, request)
		close(done)
	}()
	t.Cleanup(func() {
		disconnect()
		<-done
	})

	waitForSSEFlush(t, writer)
	require.Equal(t, "text/event-stream", writer.Header().Get("Content-Type"))
	require.Contains(t, writer.String(), "event: state")

	select {
	case <-done:
		t.Fatal("the handler returned while its client was still connected")
	case <-time.After(150 * time.Millisecond):
	}

	disconnect()
	select {
	case <-done:
	case <-time.After(2 * time.Second):
		t.Fatal("the stream outlived its client")
	}
}

// A change another component publishes reaches the open stream. Repeated
// signals for the same revision do not send duplicate state frames.
func TestServeWatchlistEventsStreamsChangedRevisionOnce(t *testing.T) {
	setupEventStoreTest(t)
	storage.SaveItem(core.MediaItem{ID: "tt7100002", Title: "Streamed twice"})

	requestCtx, disconnect := context.WithCancel(context.Background())
	writer := newSSEWriter()
	request := httptest.NewRequest(http.MethodGet, "/api/events", nil).WithContext(requestCtx)
	done := make(chan struct{})
	go func() {
		app.ServeWatchlistEvents(context.Background(), writer, request)
		close(done)
	}()
	t.Cleanup(func() {
		disconnect()
		<-done
	})

	waitForSSEFlush(t, writer)
	initialFrames := strings.Count(writer.String(), "event: state")
	require.Equal(t, 1, initialFrames, "the stream opens with the current revision")

	storage.SaveItem(core.MediaItem{ID: "tt7100004", Title: "Streamed again"})
	waitForSSEFlush(t, writer)

	require.Equal(t, initialFrames+1, strings.Count(writer.String(), "event: state"),
		"a changed revision is streamed once")

	core.GlobalHub.Broadcast()
	select {
	case <-writer.flushed:
		t.Fatal("a repeated change signal flushed a duplicate revision")
	case <-time.After(150 * time.Millisecond):
	}
	require.Equal(t, initialFrames+1, strings.Count(writer.String(), "event: state"))
}

// A long-lived stream has to keep proxies from closing it, and the keep-alive
// must not repeat a revision the client already has.
func TestServeWatchlistEventsSendsKeepAlives(t *testing.T) {
	setupEventStoreTest(t)
	storage.SaveItem(core.MediaItem{ID: "tt7100003", Title: "Keep alive"})

	previous := app.SseHeartbeatInterval
	app.SseHeartbeatInterval = 10 * time.Millisecond
	t.Cleanup(func() { app.SseHeartbeatInterval = previous })

	requestCtx, disconnect := context.WithCancel(context.Background())
	writer := newSSEWriter()
	request := httptest.NewRequest(http.MethodGet, "/api/events", nil).WithContext(requestCtx)
	done := make(chan struct{})
	go func() {
		app.ServeWatchlistEvents(context.Background(), writer, request)
		close(done)
	}()
	t.Cleanup(func() {
		disconnect()
		<-done
	})

	waitForSSEFlush(t, writer)
	deadline := time.After(2 * time.Second)
	for !strings.Contains(writer.String(), ": keep-alive") {
		select {
		case <-writer.flushed:
		case <-deadline:
			t.Fatalf("no keep-alive frame; body so far: %q", writer.String())
		}
	}

	require.Equal(t, 1, strings.Count(writer.String(), "event: state"),
		"an unchanged revision is not re-streamed on every heartbeat")
}

// A client that goes away between frames is discovered on the next write: the
// handler must return instead of spinning on a connection nobody reads.
func TestServeWatchlistEventsReturnsWhenTheWriteFails(t *testing.T) {
	setupEventStoreTest(t)
	storage.SaveItem(core.MediaItem{ID: "tt7100004", Title: "Broken pipe"})

	writer := newSSEWriter()
	writer.writeErr = errors.New("broken pipe")
	request := httptest.NewRequest(http.MethodGet, "/api/events", nil)
	done := make(chan struct{})
	go func() {
		app.ServeWatchlistEvents(context.Background(), writer, request)
		close(done)
	}()

	select {
	case <-done:
	case <-time.After(2 * time.Second):
		t.Fatal("the handler kept streaming to a connection that rejects writes")
	}
}
