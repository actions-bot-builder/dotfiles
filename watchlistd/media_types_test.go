package watchlist

import (
	"context"
	"encoding/json/v2"
	"fmt"
	"io"
	"net/http"
	"net/http/httptest"
	"os"
	"path/filepath"
	"strings"
	"sync/atomic"
	"testing"
	"time"

	catalogue "github.com/actions-bot-builder/dotfiles/watchlistd/catalogue"
	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	"github.com/actions-bot-builder/dotfiles/watchlistd/internal/config"
	storage "github.com/actions-bot-builder/dotfiles/watchlistd/storage"
	"github.com/stretchr/testify/assert"
	"github.com/stretchr/testify/require"
)

// Only next_release_date emits calendar events, and each medium has its own prefix.
func TestCalendarUsesMediumPrefixesAndIgnoresHistoricalReleaseDates(t *testing.T) {
	disableCalendarGistForTest(t)
	baseDir := t.TempDir()
	useTestStorage(t, baseDir)

	storage.SaveItem(core.MediaItem{
		ID:              "igdb:990001",
		Type:            core.MediaTypeGame,
		Title:           "Example Game A",
		NextReleaseDate: ptr("2026-11-05"),
	})
	storage.SaveItem(core.MediaItem{
		ID:              "ol:OL17076470W",
		Type:            core.MediaTypeBook,
		Title:           "Example Book",
		NextReleaseDate: ptr("2026-11-06"),
		NextReleaseUnit: ptr(uint32(2)),
		UnitName:        ptr("Volume"),
	})
	storage.SaveItem(core.MediaItem{
		ID:              "al:manga:9930013",
		Type:            core.MediaTypeManga,
		Title:           "Example Novel X",
		NextReleaseDate: ptr("2026-11-07"),
		NextReleaseUnit: ptr(uint32(42)),
		UnitName:        ptr("Chapter"),
	})
	storage.SaveItem(core.MediaItem{
		ID:              "al:novel:900001",
		Type:            core.MediaTypeNovel,
		Title:           "Example Novel A",
		NextReleaseDate: ptr("2026-11-08"),
	})
	// A historical release date alone must never reach the calendar.
	storage.SaveItem(core.MediaItem{
		ID:          "ol:OL0000001W",
		Type:        core.MediaTypeBook,
		Title:       "Old Book",
		ReleaseDate: ptr("1999-01-01"),
	})

	repoPath := t.TempDir()
	require.NoError(t, catalogue.SyncCalendar(context.Background(), repoPath, true))
	data, err := os.ReadFile(filepath.Join(baseDir, "media.ics"))
	require.NoError(t, err)
	content := string(data)

	require.Contains(t, content, "SUMMARY:🎮 Example Game A")
	require.Contains(t, content, "SUMMARY:📖 Example Book V02")
	require.Contains(t, content, "SUMMARY:📚 Example Novel X C42")
	require.Contains(t, content, "SUMMARY:📖 Example Novel A")
	require.NotContains(t, content, "Old Book")
	require.Equal(t, 4, strings.Count(content, "BEGIN:VEVENT"))
}

// Non-TV items must never reach TVMaze.
func TestTVMazeOnlyEverTouchesTVItems(t *testing.T) {
	var requests atomic.Int32
	stubHTTPClient(t, func(*http.Request) *http.Response {
		requests.Add(1)
		return jsonResponse(http.StatusOK, `{"id":1}`)
	})

	for _, item := range []core.MediaItem{
		{ID: "ol:OL17076470W", Type: core.MediaTypeBook, Title: "Book"},
		{ID: "al:manga:9930013", Type: core.MediaTypeManga, Title: "Manga"},
		{ID: "al:novel:900001", Type: core.MediaTypeNovel, Title: "Novel"},
		{ID: "igdb:990001", Type: core.MediaTypeGame, Title: "Game"},
		{ID: "tt1234567", Type: core.MediaTypeMovie, Title: "Movie"},
	} {
		changed, completed := catalogue.RefreshShowTVMazeStatus(context.Background(), &item)
		require.False(t, changed)
		require.True(t, completed)
	}
	require.Zero(t, requests.Load(), "non-TV items must never reach TVMaze")
	require.False(t, catalogue.IsRoutineScanCandidate(&core.MediaItem{ID: "igdb:990001", Type: core.MediaTypeGame}))
	require.False(t, catalogue.ShouldCheckShowWithStamp(&core.MediaItem{ID: "ol:1", Type: core.MediaTypeBook},
		core.TriggerUpdatesPayload{Force: ptr(true)}, 5, 7, core.ProviderCheckStamp{}))
}

func TestProgressEndpointTracksPagesForBooks(t *testing.T) {
	handler, _, _ := setupTestApp(t)

	create := newTestRequest(http.MethodPost, "/api/items", strings.NewReader(
		`{"id":"ol:OL17076470W","type":"book","title":"Example Book","total_units":300,"unit_name":"Page"}`,
	))
	created := httptest.NewRecorder()
	handler.ServeHTTP(created, create)
	require.Equal(t, http.StatusCreated, created.Code, created.Body.String())

	progress := newTestRequest(http.MethodPost, "/api/items/ol:OL17076470W/progress",
		strings.NewReader(`{"progress":150,"completed":false}`))
	progressResult := httptest.NewRecorder()
	handler.ServeHTTP(progressResult, progress)
	require.Equal(t, http.StatusOK, progressResult.Code, progressResult.Body.String())

	item := storage.GetItem("ol:OL17076470W")
	require.NotNil(t, item)
	require.Equal(t, core.MediaTypeBook, item.Type)
	require.NotNil(t, item.Progress)
	require.Equal(t, uint32(150), *item.Progress)
	require.Nil(t, item.CompletedAt)
	require.False(t, item.IsCompleted())

	complete := newTestRequest(http.MethodPost, "/api/items/ol:OL17076470W/progress",
		strings.NewReader(`{"completed":true}`))
	completeResult := httptest.NewRecorder()
	handler.ServeHTTP(completeResult, complete)
	require.Equal(t, http.StatusOK, completeResult.Code, completeResult.Body.String())

	item = storage.GetItem("ol:OL17076470W")
	require.NotNil(t, item)
	require.True(t, item.IsCompleted())
	require.NotNil(t, item.CompletedAt)
}

func stubIGDBServer(t *testing.T, onGames func(w http.ResponseWriter, r *http.Request, body string)) *atomic.Int32 {
	t.Helper()
	var tokenRequests atomic.Int32
	fake := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		switch r.URL.Path {
		case "/oauth2/token":
			tokenRequests.Add(1)
			assert.Equal(t, http.MethodPost, r.Method)
			w.Header().Set("Content-Type", "application/json")
			_, _ = w.Write([]byte(`{"access_token":"test-token","token_type":"bearer","expires_in":3600}`))
		case "/v4/games":
			body, err := io.ReadAll(r.Body)
			assert.NoError(t, err)
			onGames(w, r, string(body))
		default:
			http.NotFound(w, r)
		}
	}))
	t.Cleanup(fake.Close)
	previousTokenURL, previousGamesURL := catalogue.IgdbTokenURL, catalogue.IgdbGamesURL
	catalogue.IgdbTokenURL = fake.URL + "/oauth2/token"
	catalogue.IgdbGamesURL = fake.URL + "/v4/games"
	t.Cleanup(func() {
		catalogue.IgdbTokenURL = previousTokenURL
		catalogue.IgdbGamesURL = previousGamesURL
	})
	return &tokenRequests
}

func TestIGDBClientEscapesSearchLiteral(t *testing.T) {
	var bodies []string
	stubIGDBServer(t, func(w http.ResponseWriter, _ *http.Request, body string) {
		bodies = append(bodies, body)
		w.Header().Set("Content-Type", "application/json")
		_, _ = w.Write([]byte(`[]`))
	})
	client := catalogue.NewIGDBClient("test-client", "test-secret")
	for _, query := range []string{"Example Game B", `Say "Hi"`, `A\B`, "Line1\nLine2", "A\x01B", "Tab\tHere"} {
		_, err := client.SearchGames(context.Background(), query)
		require.NoError(t, err)
	}
	require.Len(t, bodies, 6)
	require.Contains(t, bodies[0], `search "Example Game B";`)
	require.Contains(t, bodies[1], `search "Say \"Hi\"";`)
	require.Contains(t, bodies[2], `search "A\\B";`)
	require.Contains(t, bodies[3], `search "Line1 Line2";`)
	require.NotContains(t, bodies[3], `Line1\nLine2`)
	require.Contains(t, bodies[4], `search "AB";`)
	require.Contains(t, bodies[5], `search "Tab Here";`)
	for _, body := range bodies {
		require.NotContains(t, body, "\x01")
		require.NotContains(t, body, "\t")
	}
}

func TestIGDBClientMapsSearchResults(t *testing.T) {
	tokenRequests := stubIGDBServer(t, func(w http.ResponseWriter, r *http.Request, body string) {
		require.Equal(t, "test-client", r.Header.Get("Client-ID"))
		require.True(t, r.Header.Get("Authorization") == "Bearer test-token", "IGDB request did not include the expected authorization")
		require.Contains(t, body, `search "Example Game B"`)
		w.Header().Set("Content-Type", "application/json")
		_, _ = w.Write([]byte(`[{"id":990001,"name":"Example Game B","summary":"Roguelike dungeon crawler","total_rating":88.5,"first_release_date":1576540800,"cover":{"image_id":"co1abc"},"platforms":[{"name":"PC"}],"genres":[{"name":"Role-playing (RPG)"}],"involved_companies":[{"company":{"name":"Example Studio"}}]}]`))
	})

	client := catalogue.NewIGDBClient("test-client", "test-secret")
	results, err := client.SearchGames(context.Background(), "Example Game B")
	require.NoError(t, err)
	require.EqualValues(t, 1, tokenRequests.Load(), "the client must exchange Twitch application credentials")
	require.Len(t, results, 1)
	result := results[0]
	require.Equal(t, "igdb:990001", result.Id)
	require.Equal(t, "Example Game B", result.Title)
	require.NotNil(t, result.Creator)
	require.Equal(t, "Example Studio", *result.Creator)
	require.NotNil(t, result.CoverUrl)
	require.Equal(t, "https://images.igdb.com/igdb/image/upload/t_cover_big/co1abc.jpg", *result.CoverUrl)
	require.NotNil(t, result.ReleaseDate)
	require.Equal(t, time.Unix(1576540800, 0).UTC().Format(time.DateOnly), *result.ReleaseDate)
	require.NotNil(t, result.Rating)
	require.InDelta(t, 88.5, float64(*result.Rating), 0.01)
}

// The Twitch token is exchanged once per server, not once per search.
func TestGamesSearchCachesTheTwitchToken(t *testing.T) {
	tokenRequests := stubIGDBServer(t, func(w http.ResponseWriter, r *http.Request, _ string) {
		require.True(t, r.Header.Get("Authorization") == "Bearer test-token", "IGDB request did not include the expected authorization")
		w.Header().Set("Content-Type", "application/json")
		_, _ = w.Write([]byte(`[{"id":990001,"name":"Example Game B"}]`))
	})

	newTestStorage(t)

	cfg := &config.Settings{}
	cfg.DotfilesWatcher.RepoPath = t.TempDir()
	cfg.TwitchNotifier.ClientID = "client"
	cfg.TwitchNotifier.ClientSecret = "secret"
	handler := newValidatedWatchlistHandler(t, cfg)

	for i := 0; i < 3; i++ {
		recorder := httptest.NewRecorder()
		handler.ServeHTTP(recorder, newTestRequest(http.MethodGet, "/api/games/search?q=Example%20Game%20B", nil))
		require.Equal(t, http.StatusOK, recorder.Code, recorder.Body.String())
		require.Contains(t, recorder.Body.String(), `"igdb:990001"`)
	}
	require.EqualValues(t, 1, tokenRequests.Load(), "the Twitch token must be cached across searches")
}

func TestListItemsFiltersByEveryMediaType(t *testing.T) {
	handler, _, _ := setupTestApp(t)
	seeds := []struct {
		id  string
		typ core.MediaType
	}{
		{"tt7000001", core.MediaTypeTV},
		{"tt7000003", core.MediaTypeMovie},
		{"ol:OL893415W", core.MediaTypeBook},
		{"al:manga:9930013", core.MediaTypeManga},
		{"al:novel:900001", core.MediaTypeNovel},
		{"igdb:990001", core.MediaTypeGame},
	}
	for _, seed := range seeds {
		create := newTestRequest(http.MethodPost, "/api/items", strings.NewReader(
			fmt.Sprintf(`{"id":%q,"type":%q,"title":"Title"}`, seed.id, seed.typ),
		))
		created := httptest.NewRecorder()
		handler.ServeHTTP(created, create)
		require.Equal(t, http.StatusCreated, created.Code, created.Body.String())
	}

	for _, seed := range seeds {
		t.Run(string(seed.typ), func(t *testing.T) {
			listed := httptest.NewRecorder()
			handler.ServeHTTP(listed, newTestRequest(
				http.MethodGet, "/api/items?type="+string(seed.typ), nil))
			require.Equal(t, http.StatusOK, listed.Code, listed.Body.String())

			var items []struct {
				ID   string         `json:"id"`
				Type core.MediaType `json:"type"`
			}
			require.NoError(t, json.Unmarshal(listed.Body.Bytes(), &items))
			require.Len(t, items, 1, "type filter must isolate %s", seed.typ)
			// IDs are canonicalised to lower case by the storage layer; both
			// OpenLibrary and AniList identifiers are case-insensitive.
			require.True(t, strings.EqualFold(seed.id, items[0].ID), items[0].ID)
			require.Equal(t, seed.typ, items[0].Type)
		})
	}
}

func TestGameStatusPatchRoundTrips(t *testing.T) {
	handler, _, _ := setupTestApp(t)

	create := newTestRequest(http.MethodPost, "/api/items", strings.NewReader(
		`{"id":"igdb:990001","type":"game","title":"Example Game B"}`,
	))
	created := httptest.NewRecorder()
	handler.ServeHTTP(created, create)
	require.Equal(t, http.StatusCreated, created.Code, created.Body.String())

	for index, status := range []string{"Playing", "On hold", ""} {
		patch := newTestRequest(http.MethodPatch, "/api/items/igdb:990001",
			strings.NewReader(fmt.Sprintf(`{"operation_id":"game-status-%d","status":%q}`, index, status)))
		patched := httptest.NewRecorder()
		handler.ServeHTTP(patched, patch)
		require.Equal(t, http.StatusOK, patched.Code, patched.Body.String())

		item := storage.GetItem("igdb:990001")
		require.NotNil(t, item)
		if status == "" {
			require.Nil(t, item.Status, "an empty status must clear the field")
			continue
		}
		require.NotNil(t, item.Status)
		require.Equal(t, status, *item.Status)
	}
}

// Snapshot serialization must round-trip every media type.
func TestSnapshotRoundTripsUnifiedItems(t *testing.T) {
	state := core.EmptyWatchlistState()
	state.Items["ol:OL17076470W"] = core.MediaItem{
		ID: "ol:OL17076470W", Type: core.MediaTypeBook, Title: "Example Book",
		Creator: ptr("Carlos Sisí"), AddedAt: time.Now().UTC(),
		Progress: ptr(uint32(120)), TotalUnits: ptr(uint32(300)), UnitName: ptr("Page"),
	}
	state.Items["igdb:990001"] = core.MediaItem{
		ID: "igdb:990001", Type: core.MediaTypeGame, Title: "Example Game B", AddedAt: time.Now().UTC(),
	}
	state.Trash["al:manga:9930013"] = core.MediaItem{
		ID: "al:manga:9930013", Type: core.MediaTypeManga, Title: "Example Novel X", AddedAt: time.Now().UTC(),
	}

	encoded, err := json.Marshal(storage.SnapshotFromState(state))
	require.NoError(t, err)
	require.Contains(t, string(encoded), `"schema_version":2`)
	require.Contains(t, string(encoded), `"items"`)
	require.Contains(t, string(encoded), `"ol:OL17076470W"`)

	root := t.TempDir()
	require.NoError(t, os.MkdirAll(root, 0o755))
	require.NoError(t, storage.WriteSnapshot(root, storage.SnapshotFromState(state)))
	snapshot, err := storage.ReadSnapshot(root)
	require.NoError(t, err)
	roundTripped := storage.StateFromSnapshot(snapshot)
	require.Equal(t, core.MediaTypeBook, roundTripped.Items["ol:ol17076470w"].Type)
	require.Equal(t, uint32(300), *roundTripped.Items["ol:ol17076470w"].TotalUnits)
	require.Equal(t, core.MediaTypeGame, roundTripped.Items["igdb:990001"].Type)
	require.Equal(t, core.MediaTypeManga, roundTripped.Trash["al:manga:9930013"].Type)
}
