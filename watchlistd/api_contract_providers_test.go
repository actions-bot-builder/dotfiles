package watchlist

import (
	"context"
	"fmt"
	"net/http"
	"net/http/httptest"
	"os"
	"path/filepath"
	"strings"
	"sync/atomic"
	"testing"
	"time"

	app "github.com/actions-bot-builder/dotfiles/watchlistd/app"
	catalogue "github.com/actions-bot-builder/dotfiles/watchlistd/catalogue"
	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	storage "github.com/actions-bot-builder/dotfiles/watchlistd/storage"
	"github.com/stretchr/testify/assert"
	"github.com/stretchr/testify/require"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
)

// stubTVMaze points the shared HTTP client at canned TVMaze payloads so the
// generated TV contract can be exercised in-process. The client is restored
// after the test.
func stubTVMaze(t *testing.T, showID uint64, detailsJSON string) {
	t.Helper()
	previous, previousWikidata := core.HttpClient, catalogue.WikidataHTTPClient
	stub := &http.Client{Transport: roundTripFunc(func(req *http.Request) *http.Response {
		switch {
		case strings.Contains(req.URL.Path, "/lookup/shows"):
			return jsonResponse(http.StatusOK, fmt.Sprintf(`{"id":%d}`, showID))
		case strings.Contains(req.URL.Path, fmt.Sprintf("/shows/%d", showID)):
			return jsonResponse(http.StatusOK, detailsJSON)
		default:
			return jsonResponse(http.StatusNotFound, `{}`)
		}
	})}
	core.HttpClient, catalogue.WikidataHTTPClient = stub, stub
	t.Cleanup(func() { core.HttpClient, catalogue.WikidataHTTPClient = previous, previousWikidata })
}

func TestGeneratedClientRefreshAppliesTVMazeMetadata(t *testing.T) {
	client := newContractClient(t)
	ctx := context.Background()
	stubTVMaze(t, 4321, `{"id":4321,"status":"Running","summary":"<p>A mystery drama.</p>"}`)

	title := "Canned Show"
	created, err := client.CreateItemWithResponse(ctx, watchlistapi.CreateItemJSONRequestBody{
		Id: "tt5000001", Type: watchlistapi.CreateItemInputTypeTv, Title: &title,
	})
	require.NoError(t, err)
	require.Equal(t, http.StatusCreated, created.StatusCode())
	// CreateItem starts a detached metadata refresh that reads the stubbed
	// client; drain it before Cleanup restores the globals.
	core.WaitForWatchlistBackgroundJobs()

	checked, err := client.RefreshItemMetadataWithResponse(ctx, "tt5000001")
	require.NoError(t, err)
	require.Equal(t, http.StatusOK, checked.StatusCode())
	require.NotNil(t, checked.JSON200.Status)
	require.Equal(t, string(core.MediaStatusRunning), *checked.JSON200.Status)
	require.NotNil(t, checked.JSON200.Synopsis)
	require.Equal(t, "A mystery drama.", *checked.JSON200.Synopsis, "HTML from TVMaze must be stripped")
	require.NotNil(t, checked.JSON200.TvmazeId)
	require.Equal(t, int64(4321), *checked.JSON200.TvmazeId)

	// Check times are per-machine state: they must be recorded in the local
	// throttle cache, not written into the shared show metadata.
	_, recorded := core.GetItemLastChecked("tt5000001")
	require.True(t, recorded, "a completed refresh must land in the local throttle cache")

	stored := storage.GetItem("tt5000001")
	require.NotNil(t, stored)
	require.Equal(t, string(core.MediaStatusRunning), *stored.Status, "persisted state must match the API response")
	require.Equal(t, uint64(4321), *stored.TvmazeID)
}

// Closing the app cancels the request, not the provider pass.
func TestRefreshItemMetadataFinishesAfterTheRequestIsCancelled(t *testing.T) {
	omdb := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		assert.NoError(t, r.Context().Err(), "the provider call must not inherit the dead request context")
		w.Header().Set("Content-Type", "application/json")
		_, _ = w.Write([]byte(`{"Response":"true","Plot":"Spice and sand."}`))
	}))
	t.Cleanup(omdb.Close)
	t.Setenv("OMDB_API_KEY", testOMDbAPIKey)
	t.Setenv("OMDB_API_URL", omdb.URL+"/")

	handler, _, _ := setupTestApp(t)
	storage.SaveItem(core.MediaItem{ID: "tt5000011", Title: "Canned Movie", Type: core.MediaTypeMovie})

	request := httptest.NewRequest(http.MethodPost, "/api/items/tt5000011/refresh", nil)
	cancelled, cancel := context.WithCancel(request.Context())
	cancel()
	recorder := httptest.NewRecorder()
	handler.ServeHTTP(recorder, request.WithContext(cancelled))

	require.Equal(t, http.StatusOK, recorder.Code)
	stored := storage.GetItem("tt5000011")
	require.NotNil(t, stored)
	require.NotNil(t, stored.Synopsis, "the cancelled request must not skip the OMDb lookup")
	require.Equal(t, "Spice and sand.", *stored.Synopsis)
}

func TestBatchUpdateShowsFinishesAfterTheRequestIsCancelled(t *testing.T) {
	handler, _, _ := setupTestApp(t)
	storage.SaveItem(core.MediaItem{ID: "tt5000012", Title: "Scanned Show", Type: core.MediaTypeTV})
	stubTVMaze(t, 9876, `{"id":9876,"status":"Ended","summary":"<p>Finished.</p>"}`)

	request := httptest.NewRequest(http.MethodPost, "/api/shows/batch-update",
		strings.NewReader(`{"force":true}`))
	request.Header.Set("Content-Type", "application/json")
	cancelled, cancel := context.WithCancel(request.Context())
	cancel()
	recorder := httptest.NewRecorder()
	handler.ServeHTTP(recorder, request.WithContext(cancelled))

	require.Equal(t, http.StatusOK, recorder.Code)
	require.Contains(t, recorder.Body.String(), `"updated_count":1`)
	stored := storage.GetItem("tt5000012")
	require.NotNil(t, stored)
	require.NotNil(t, stored.Status, "a cancelled scan must still reach every candidate")
	require.Equal(t, string(core.MediaStatusEnded), *stored.Status)
}

// A second click while the first pass waits on OMDb is answered from the store.
func TestRefreshItemMetadataSkipsADuplicatePass(t *testing.T) {
	handler, _, _ := setupTestApp(t)
	storage.SaveItem(core.MediaItem{ID: "tt5000021", Title: "Gated Movie", Type: core.MediaTypeMovie})

	entered := make(chan struct{})
	release := make(chan struct{})
	var calls atomic.Int32
	original := catalogue.MovieMetadataLookup
	t.Cleanup(func() { catalogue.MovieMetadataLookup = original })
	catalogue.MovieMetadataLookup = func(context.Context, string) (catalogue.MovieMetadata, error) {
		if calls.Add(1) == 1 {
			close(entered)
			select {
			case <-release:
			case <-time.After(10 * time.Second):
			}
		}
		return catalogue.MovieMetadata{Synopsis: "Fetched once."}, nil
	}

	firstDone := make(chan int, 1)
	go func() {
		firstDone <- do(t, handler, http.MethodPost, "/api/items/tt5000021/refresh", nil).Code
	}()
	<-entered

	duplicateDone := make(chan int, 1)
	go func() {
		duplicateDone <- do(t, handler, http.MethodPost, "/api/items/tt5000021/refresh", nil).Code
	}()
	select {
	case code := <-duplicateDone:
		require.Equal(t, http.StatusOK, code, "the duplicate is answered, not refused")
	case <-time.After(2 * time.Second):
		close(release)
		t.Fatal("a duplicate refresh must answer without waiting on the running pass")
	}

	close(release)
	require.Equal(t, http.StatusOK, <-firstDone)
	require.EqualValues(t, 1, calls.Load())
	require.Equal(t, "Fetched once.", *storage.GetItem("tt5000021").Synopsis)
}

func TestGeneratedClientRefreshItemMetadataUsesOMDb(t *testing.T) {
	omdb := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		assert.Equal(t, "short", r.URL.Query().Get("plot"))
		assert.NotEmpty(t, r.URL.Query().Get("apikey"))
		w.Header().Set("Content-Type", "application/json")
		switch r.URL.Query().Get("i") {
		case "tt5000002":
			_, _ = w.Write([]byte(`{"Response":"true","Plot":"Spice and sand.","Genre":"Action, Sci-Fi"}`))
		case "tt5000003":
			_, _ = w.Write([]byte(`{"Response":"False","Error":"Movie not found!"}`))
		case "tt5000004":
			_, _ = w.Write([]byte(`{"Response":"False","Error":"Invalid API key!"}`))
		default:
			http.NotFound(w, r)
		}
	}))
	t.Cleanup(omdb.Close)
	t.Setenv("OMDB_API_KEY", testOMDbAPIKey)
	t.Setenv("OMDB_API_URL", omdb.URL+"/")

	client := newContractClient(t)
	ctx := context.Background()

	title := "Refreshed Movie"
	_, err := client.CreateItemWithResponse(ctx, watchlistapi.CreateItemJSONRequestBody{
		Id: "tt5000002", Type: watchlistapi.CreateItemInputTypeMovie, Title: &title,
	})
	require.NoError(t, err)

	refreshed, err := client.RefreshItemMetadataWithResponse(ctx, "tt5000002")
	require.NoError(t, err)
	require.Equal(t, http.StatusOK, refreshed.StatusCode())
	require.NotNil(t, refreshed.JSON200.Synopsis)
	require.Equal(t, "Spice and sand.", *refreshed.JSON200.Synopsis)
	require.Equal(t, "Spice and sand.", *storage.GetItem("tt5000002").Synopsis)
	require.NotNil(t, refreshed.JSON200.Genres)
	require.Equal(t, []string{"Action", "Sci-Fi"}, *refreshed.JSON200.Genres,
		"the OMDb genre list has to reach the item")
	require.Equal(t, []string{"ACTION", "SCI-FI"}, *storage.GetItem("tt5000002").Tags,
		"the OMDb genres have to become the film's tags")

	// A provider that knows no such title answered; the refresh has nothing to
	// update, and a 502 there would make the client toast a fact the user cannot
	// act on.
	_, err = client.CreateItemWithResponse(ctx, watchlistapi.CreateItemJSONRequestBody{
		Id: "tt5000003", Type: watchlistapi.CreateItemInputTypeMovie, Title: &title,
	})
	require.NoError(t, err)
	unknown, err := client.RefreshItemMetadataWithResponse(ctx, "tt5000003")
	require.NoError(t, err)
	require.Equal(t, http.StatusOK, unknown.StatusCode())
	require.Nil(t, unknown.JSON200.Synopsis)
	require.Nil(t, storage.GetItem("tt5000003").Synopsis)

	// A rejected key is a real provider failure and must stay the documented
	// 502, not a silent 200 with missing metadata.
	_, err = client.CreateItemWithResponse(ctx, watchlistapi.CreateItemJSONRequestBody{
		Id: "tt5000004", Type: watchlistapi.CreateItemInputTypeMovie, Title: &title,
	})
	require.NoError(t, err)
	failed, err := client.RefreshItemMetadataWithResponse(ctx, "tt5000004")
	require.NoError(t, err)
	require.Equal(t, http.StatusBadGateway, failed.StatusCode())
	require.NotNil(t, failed.JSON502)
	require.Equal(t, string(core.ApiErrorOmdbRefreshFailed), failed.JSON502.Code)
}

func TestGeneratedClientSearchGamesUsesIGDB(t *testing.T) {
	stubIGDBServer(t, func(w http.ResponseWriter, _ *http.Request, body string) {
		if strings.Contains(body, "explode") {
			http.Error(w, "boom", http.StatusInternalServerError)
			return
		}
		w.Header().Set("Content-Type", "application/json")
		_, _ = w.Write([]byte(`[{"id":990001,"name":"Example Game B","summary":"Roguelike","total_rating":88.5,"first_release_date":1576540800,"cover":{"image_id":"co1abc"},"platforms":[{"name":"PC"}],"genres":[{"name":"Role-playing (RPG)"}],"involved_companies":[{"company":{"name":"Example Studio"}}]}]`))
	})

	client := newContractClient(t)
	ctx := context.Background()

	search, err := client.SearchGamesWithResponse(ctx, &watchlistapi.SearchGamesParams{Q: "Example Game B"})
	require.NoError(t, err)
	require.Equal(t, http.StatusOK, search.StatusCode())
	require.Len(t, *search.JSON200, 1)
	result := (*search.JSON200)[0]
	require.Equal(t, "igdb:990001", result.Id)
	require.Equal(t, "Example Game B", result.Title)
	require.NotNil(t, result.Creator)
	require.Equal(t, "Example Studio", *result.Creator)
	require.NotNil(t, result.CoverUrl)
	require.Equal(t, "https://images.igdb.com/igdb/image/upload/t_cover_big/co1abc.jpg", *result.CoverUrl)
	require.NotNil(t, result.Rating)
	require.InDelta(t, 88.5, float64(*result.Rating), 0.01)

	failure, err := client.SearchGamesWithResponse(ctx, &watchlistapi.SearchGamesParams{Q: "explode"})
	require.NoError(t, err)
	require.Equal(t, http.StatusBadGateway, failure.StatusCode())
	require.NotNil(t, failure.JSON502)
	require.Equal(t, string(core.ApiErrorIgdbError), failure.JSON502.Code)
}

func TestGeneratedClientSyncCalendarWritesLocalICS(t *testing.T) {
	handler, baseDir, _ := setupTestApp(t)
	server := httptest.NewServer(handler)
	t.Cleanup(server.Close)
	client, err := watchlistapi.NewClientWithResponses(server.URL)
	require.NoError(t, err)

	response, err := client.SyncCalendarWithResponse(context.Background())
	require.NoError(t, err)
	require.Equal(t, http.StatusOK, response.StatusCode())
	require.NotNil(t, response.JSON200)
	require.Equal(t, string(app.CalendarSyncStatusSynced), response.JSON200.Status)

	content, err := os.ReadFile(filepath.Join(baseDir, "media.ics"))
	require.NoError(t, err, "without a publish token the calendar must still be written locally")
	require.Contains(t, string(content), "BEGIN:VCALENDAR")
}
