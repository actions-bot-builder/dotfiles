package watchlist

import (
	"context"
	"net/http"
	"net/http/httptest"
	"os"
	"path/filepath"
	"testing"

	catalogue "github.com/actions-bot-builder/dotfiles/watchlistd/catalogue"
	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	lan "github.com/actions-bot-builder/dotfiles/watchlistd/media/lan"
	storage "github.com/actions-bot-builder/dotfiles/watchlistd/storage"
	"github.com/stretchr/testify/assert"
	"github.com/stretchr/testify/require"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
)

// The generated ListItems contract must resolve the item's local media path on
// this host, so mymedia never has to crawl the marked folders itself.
func seedMarkedMedia(t *testing.T, baseDir, folder, file string) string {
	t.Helper()
	mediaRoot := filepath.Join(baseDir, "media")
	showDir := filepath.Join(mediaRoot, folder)
	require.NoError(t, os.MkdirAll(showDir, 0755))
	require.NoError(t, os.WriteFile(filepath.Join(showDir, file), []byte("dummy"), 0644))
	require.NoError(t, os.WriteFile(
		filepath.Join(baseDir, lan.MarkedFoldersFilename),
		[]byte(`["`+mediaRoot+`"]`),
		0644,
	))
	return showDir
}

func TestGeneratedClientListItemsIncludesLocalPath(t *testing.T) {
	handler, baseDir, _ := setupTestApp(t)
	showDir := seedMarkedMedia(t, baseDir, "Example Series A", "ep1.mkv")

	addItem(t, handler, core.CreateItemPayload{ID: "tt7100001", Title: "Example Series A", Type: core.MediaTypeTV})
	addItem(t, handler, core.CreateItemPayload{ID: "tt7100002", Title: "Not On Disk", Type: core.MediaTypeTV})
	lan.InvalidateLocalPathCache()

	recorder := do(t, handler, http.MethodGet, "/api/items", nil)
	requireStatus(t, recorder, http.StatusOK)
	items := decodeJSON[[]watchlistapi.MediaItem](t, recorder)
	require.Len(t, items, 2)

	byID := map[string]*string{}
	for i := range items {
		byID[items[i].Id] = items[i].LocalPath
	}
	require.NotNil(t, byID["tt7100001"], "the show with a matching folder must carry local_path")
	require.Equal(t, showDir, *byID["tt7100001"])
	require.Nil(t, byID["tt7100002"])

	get := do(t, handler, http.MethodGet, "/api/items/tt7100001", nil)
	requireStatus(t, get, http.StatusOK)
	item := decodeJSON[watchlistapi.MediaItem](t, get)
	require.NotNil(t, item.LocalPath)
	require.Equal(t, showDir, *item.LocalPath)
}

// Single-item endpoints used by the client must resolve local_path just like the
// list endpoint; otherwise a synopsis refresh erases the Open/local badge.
func TestGeneratedClientSingleItemEndpointsPreserveLocalPath(t *testing.T) {
	handler, baseDir, _ := setupTestApp(t)
	server := httptest.NewServer(handler)
	t.Cleanup(server.Close)
	client, err := watchlistapi.NewClientWithResponses(server.URL)
	require.NoError(t, err)

	showDir := seedMarkedMedia(t, baseDir, "Example Novel C", "Example Novel C.mkv")

	omdb := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		w.Header().Set("Content-Type", "application/json")
		_, _ = w.Write([]byte(`{"Response":"true","Plot":"Spice and sand."}`))
	}))
	t.Cleanup(omdb.Close)
	t.Setenv("OMDB_API_KEY", testOMDbAPIKey)
	t.Setenv("OMDB_API_URL", omdb.URL+"/")

	addItem(t, handler, core.CreateItemPayload{ID: "tt8100001", Title: "Example Novel C", Type: core.MediaTypeMovie})
	addItem(t, handler, core.CreateItemPayload{ID: "tt8100002", Title: "Not On Disk", Type: core.MediaTypeMovie})
	lan.InvalidateLocalPathCache()

	ctx := context.Background()
	notes := "Rewatch before part two"
	patched, err := client.PatchItemWithResponse(ctx, "tt8100001", watchlistapi.PatchItemJSONRequestBody{
		OperationId: "contract-local-path-patch", Notes: &notes,
	})
	require.NoError(t, err)
	require.Equal(t, http.StatusOK, patched.StatusCode())
	require.NotNil(t, patched.JSON200.LocalPath)
	require.Equal(t, showDir, *patched.JSON200.LocalPath)

	refreshed, err := client.RefreshItemMetadataWithResponse(ctx, "tt8100001")
	require.NoError(t, err)
	require.Equal(t, http.StatusOK, refreshed.StatusCode())
	require.NotNil(t, refreshed.JSON200.LocalPath)
	require.Equal(t, showDir, *refreshed.JSON200.LocalPath)

	other, err := client.GetItemWithResponse(ctx, "tt8100002")
	require.NoError(t, err)
	require.Nil(t, other.JSON200.LocalPath)
}

// The generated batch-update endpoint replaces mymedia's per-show refresh loop:
// one call must scan the selected shows and report how many changed.
func TestGeneratedClientBatchUpdateShowsRunsOneProviderScan(t *testing.T) {
	previousDelay := catalogue.CandidateDelay
	catalogue.CandidateDelay = 0
	t.Cleanup(func() { catalogue.CandidateDelay = previousDelay })

	client := newContractClient(t)
	ctx := context.Background()

	title := "Batch Show"
	_, err := client.CreateItemWithResponse(ctx, watchlistapi.CreateItemJSONRequestBody{
		Id: "tt7200001", Type: watchlistapi.CreateItemInputTypeTv, Title: &title,
	})
	require.NoError(t, err)
	// Item creation refreshes TV metadata in the background; let it settle so the
	// batch scan sees the same starting state a real user would.
	core.WaitForWatchlistBackgroundJobs()
	stubTVMaze(t, 777, `{"id":777,"status":"Running","summary":"<p>Freshly scanned.</p>"}`)

	force := true
	updated, err := client.BatchUpdateShowsWithResponse(ctx, watchlistapi.BatchUpdateShowsJSONRequestBody{Force: &force})
	require.NoError(t, err)
	require.Equal(t, http.StatusOK, updated.StatusCode())
	require.NotNil(t, updated.JSON200)
	require.Equal(t, int64(1), updated.JSON200.UpdatedCount)

	stored := storage.GetItem("tt7200001")
	require.NotNil(t, stored)
	require.Equal(t, string(core.MediaStatusRunning), *stored.Status)
	require.Equal(t, "Freshly scanned.", *stored.Synopsis)
}

// The preview endpoint is how the desktop dialog asks the daemon which series a
// scan would touch; it must use the scan's own selection and never scan itself.
func TestGeneratedClientBatchUpdatePreviewMatchesTheScanSelection(t *testing.T) {
	previousDelay := catalogue.CandidateDelay
	catalogue.CandidateDelay = 0
	t.Cleanup(func() { catalogue.CandidateDelay = previousDelay })

	client := newContractClient(t)
	ctx := context.Background()
	stubTVMaze(t, 881, `{"id":881,"status":"Running","summary":"<p>Planned.</p>"}`)

	for _, id := range []string{"tt7300001", "tt7300002"} {
		title := "Planned Show " + id
		_, err := client.CreateItemWithResponse(ctx, watchlistapi.CreateItemJSONRequestBody{
			Id: id, Type: watchlistapi.CreateItemInputTypeTv, Title: &title,
		})
		require.NoError(t, err)
	}
	movieTitle := "Planned Movie"
	_, err := client.CreateItemWithResponse(ctx, watchlistapi.CreateItemJSONRequestBody{
		Id: "tt7300003", Type: watchlistapi.CreateItemInputTypeMovie, Title: &movieTitle,
	})
	require.NoError(t, err)
	core.WaitForWatchlistBackgroundJobs()

	force := true
	forced, err := client.PreviewBatchUpdateShowsWithResponse(ctx,
		&watchlistapi.PreviewBatchUpdateShowsParams{Force: &force})
	require.NoError(t, err)
	require.Equal(t, http.StatusOK, forced.StatusCode())
	require.NotNil(t, forced.JSON200)
	require.Equal(t, int64(2), forced.JSON200.TrackedCount)
	require.Equal(t, int64(2), forced.JSON200.SelectedCount)

	// Run the scan the preview described, then ask again: the heuristics must
	// now report nothing due, which is exactly what the next scan would do.
	scanned, err := client.BatchUpdateShowsWithResponse(ctx,
		watchlistapi.BatchUpdateShowsJSONRequestBody{Force: &force})
	require.NoError(t, err)
	require.Equal(t, http.StatusOK, scanned.StatusCode())

	no := false
	heuristics, err := client.PreviewBatchUpdateShowsWithResponse(ctx,
		&watchlistapi.PreviewBatchUpdateShowsParams{IncludeEnded: &no, IncludeFuture: &no})
	require.NoError(t, err)
	require.Equal(t, http.StatusOK, heuristics.StatusCode())
	require.Equal(t, int64(2), heuristics.JSON200.TrackedCount)
	require.Equal(t, int64(0), heuristics.JSON200.SelectedCount)
}

// The generated metadata preview endpoint is the only path a client may use to
// look up provider metadata for an item that is not in the watchlist yet.
func TestGeneratedClientMetadataPreview(t *testing.T) {
	for _, tc := range []struct {
		name         string
		id           string
		mediaType    watchlistapi.GetMetadataPreviewParamsType
		omdbBody     string
		tvmazeBody   string
		wantSynopsis string
		wantGenres   []string
		wantPoster   string
		wantStatus   string
		wantTotal    int64
	}{
		{
			name:         "OMDb for movies",
			id:           "tt7300001",
			mediaType:    watchlistapi.GetMetadataPreviewParamsTypeMovie,
			omdbBody:     `{"Response":"true","Plot":"Spice and sand.","Genre":"Action, Drama","Poster":"https://img.test/example novel.jpg","totalSeasons":"3"}`,
			wantSynopsis: "Spice and sand.",
			wantGenres:   []string{"Action", "Drama"},
			wantPoster:   "https://img.test/example novel.jpg",
			wantTotal:    3,
		},
		{
			name:         "TVMaze for series",
			id:           "tt7400001",
			mediaType:    watchlistapi.GetMetadataPreviewParamsTypeTv,
			tvmazeBody:   `{"id":900,"status":"Running","summary":"<p>Space opera.</p>","genres":["Drama","Sci-Fi"],"image":{"original":"https://img.test/show.jpg"},"_embedded":{"seasons":[{"number":1,"premiereDate":"2020-01-01"},{"number":2,"premiereDate":"2021-01-01"},{"number":3}]}}`,
			wantSynopsis: "Space opera.",
			wantGenres:   []string{"Drama", "Sci-Fi"},
			wantPoster:   "https://img.test/show.jpg",
			wantStatus:   string(core.MediaStatusRunning),
			wantTotal:    2,
		},
	} {
		t.Run(tc.name, func(t *testing.T) {
			client := newContractClient(t)
			if tc.omdbBody != "" {
				omdb := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
					assert.Equal(t, tc.id, r.URL.Query().Get("i"))
					w.Header().Set("Content-Type", "application/json")
					_, _ = w.Write([]byte(tc.omdbBody))
				}))
				t.Cleanup(omdb.Close)
				t.Setenv("OMDB_API_KEY", testOMDbAPIKey)
				t.Setenv("OMDB_API_URL", omdb.URL+"/")
			}
			if tc.tvmazeBody != "" {
				stubTVMaze(t, 900, tc.tvmazeBody)
			}
			mediaType := tc.mediaType
			preview, err := client.GetMetadataPreviewWithResponse(context.Background(), &watchlistapi.GetMetadataPreviewParams{Id: tc.id, Type: &mediaType})
			require.NoError(t, err)
			require.Equal(t, http.StatusOK, preview.StatusCode())
			require.NotNil(t, preview.JSON200)
			require.Equal(t, tc.wantSynopsis, *preview.JSON200.Synopsis)
			require.Equal(t, tc.wantGenres, *preview.JSON200.Genres)
			require.Equal(t, tc.wantPoster, *preview.JSON200.PosterUrl)
			require.Equal(t, tc.wantTotal, *preview.JSON200.TotalUnits)
			if tc.wantStatus != "" {
				require.Equal(t, tc.wantStatus, *preview.JSON200.Status)
			}
		})
	}
}
