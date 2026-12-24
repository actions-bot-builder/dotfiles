package watchlist

import (
	"context"
	"net/http"
	"strconv"
	"strings"
	"testing"
	"time"

	"github.com/actions-bot-builder/dotfiles/watchlistd/anilist"
	app "github.com/actions-bot-builder/dotfiles/watchlistd/app"
	catalogue "github.com/actions-bot-builder/dotfiles/watchlistd/catalogue"
	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	storage "github.com/actions-bot-builder/dotfiles/watchlistd/storage"
	watchorder "github.com/actions-bot-builder/dotfiles/watchlistd/watchorder"
	"github.com/samber/lo"
	"github.com/stretchr/testify/require"
)

func TestRefreshShowTVMazePopulatesMetadata(t *testing.T) {
	stubHTTPClient(t, func(req *http.Request) *http.Response {
		switch {
		case strings.Contains(req.URL.String(), "lookup"):
			return jsonResponse(http.StatusOK, `{"id": 123}`)
		case strings.Contains(req.URL.String(), "shows/123"):
			return jsonResponse(http.StatusOK, `{
				"id": 123,
				"status": "Running",
				"summary": "<p>A thrilling series about <b>power</b> &amp; survival.</p>",
				"genres": ["Drama", "Comedy"],
				"_embedded": {
					"seasons": [
						{"number": 1, "premiereDate": "2020-01-01"},
						{"number": 2, "premiereDate": "2026-12-31"}
					]
				}
			}`)
		default:
			return jsonResponse(http.StatusNotFound, `{}`)
		}
	})

	show := core.MediaItem{Type: core.MediaTypeTV, ID: "tt2000000"}
	require.True(t, catalogue.RefreshShowTVMaze(context.Background(), &show))

	require.Equal(t, uint64(123), *show.TvmazeID)
	require.Equal(t, "Running", *show.Status)
	require.Equal(t, []string{"Drama", "Comedy"}, *show.Genres)
	require.Equal(t, []string{"DRAMA", "COMEDY"}, *show.Tags)
	require.Equal(t, uint32(1), *show.TotalUnits)
	require.Equal(t, uint32(2), *show.NextReleaseUnit)
	require.Equal(t, "2026-12-31", *show.NextReleaseDate)
	require.NotNil(t, show.LastCheckedAt)
}

func TestRefreshShowTVMazeCorrectsStaleAnimeSeasonCount(t *testing.T) {
	setupEventStoreTest(t)
	show := core.MediaItem{
		ID: "tt13463778", Type: core.MediaTypeTV, Title: "Example Series D",
		TvmazeID: ptr(uint64(54901)), TotalUnits: ptr(uint32(3)), Progress: ptr(uint32(2)),
		Tags: &[]string{core.AnimeTag}, Status: statusPtr(core.MediaStatusRunning),
	}
	storage.SaveItem(show)
	stubTVMazeOK(t, `{
		"id": 54901,
		"status": "Running",
		"_embedded": {"seasons": [
			{"number": 1, "premiereDate": "2021-07-02", "endDate": "2021-09-18"},
			{"number": 2, "premiereDate": "2023-10-06", "endDate": "2023-12-22"}
		]}
	}`)

	before := core.CloneMediaItem(show)
	require.True(t, catalogue.RefreshShowTVMaze(context.Background(), &show))
	require.Equal(t, uint32(2), *show.TotalUnits,
		"an anime's current provider season list can correct a stale higher sidecar count")
	require.True(t, storage.UpdateItemTVMazeMetadata(before, show))
	reloaded := storage.GetItem(show.ID)
	require.NotNil(t, reloaded)
	require.Equal(t, uint32(2), *reloaded.TotalUnits,
		"the corrected count must replace the stale TVMaze-derived value in storage")
}

func TestRefreshShowTVMazeKeepsSeasonsTheUserWatched(t *testing.T) {
	setupEventStoreTest(t)
	show := core.MediaItem{
		ID: "tt13463779", Type: core.MediaTypeTV, Title: "Example Series D",
		TvmazeID: ptr(uint64(54902)), TotalUnits: ptr(uint32(3)),
		Progress: ptr(uint32(3)), Tags: &[]string{core.AnimeTag}, Status: statusPtr(core.MediaStatusRunning),
	}
	storage.SaveItem(show)
	stubTVMazeOK(t, `{
		"id": 54902,
		"status": "Running",
		"_embedded": {"seasons": [
			{"number": 1, "premiereDate": "2021-07-02", "endDate": "2021-09-18"},
			{"number": 2, "premiereDate": "2023-10-06", "endDate": "2023-12-22"}
		]}
	}`)

	before := core.CloneMediaItem(show)
	catalogue.RefreshShowTVMaze(context.Background(), &show)
	require.Equal(t, uint32(3), *show.TotalUnits,
		"a provider that lists fewer seasons must not erase seasons the user watched")
	require.True(t, storage.UpdateItemTVMazeMetadata(before, show))
	require.Equal(t, uint32(3), *storage.GetItem(show.ID).TotalUnits)
}

func TestRefreshShowTVMazeStripsHTMLSynopsis(t *testing.T) {
	for _, tc := range []struct {
		name     string
		summary  string
		contains []string
		absent   []string
	}{
		{
			name:     "inline formatting",
			summary:  "<p>A thrilling series about <b>power</b> &amp; survival.</p>",
			contains: []string{"A thrilling series about power & survival."},
			absent:   []string{"<p>", "<b>", "&amp;"},
		},
		{
			name:     "block formatting",
			summary:  "<p>Based on the bestselling book series <i>A Song of Ice and Fire</i> by George R.R. Martin.<br />In the <b>Example Series B</b>, you either win or you die.</p>",
			contains: []string{"Based on the bestselling book series A Song of Ice and Fire", "In the Example Series B, you either win or you die."},
			absent:   []string{"<i>", "<b>", "<br />"},
		},
	} {
		t.Run(tc.name, func(t *testing.T) {
			stubTVMazeOK(t, `{"id": 82, "status": "Ended", "summary": `+strconv.Quote(tc.summary)+`}`)
			show := core.MediaItem{Type: core.MediaTypeTV, ID: "tt7000006", TvmazeID: ptr(uint64(82))}
			require.True(t, catalogue.RefreshShowTVMaze(context.Background(), &show))
			require.NotNil(t, show.Synopsis)
			for _, want := range tc.contains {
				require.Contains(t, *show.Synopsis, want)
			}
			for _, absent := range tc.absent {
				require.NotContains(t, *show.Synopsis, absent)
			}
		})
	}
}

func TestRefreshShowTVMazeMergesGenreTags(t *testing.T) {
	for _, tc := range []struct {
		name   string
		genres string
		tags   []string
		want   []string
	}{
		{"keeps user tags", `["Drama"]`, []string{"PERSONAL"}, []string{"PERSONAL", "DRAMA"}},
		{"no duplicate case-insensitively", `["Drama", "Comedy"]`, []string{"personal", "drama"},
			[]string{"personal", "drama", "COMEDY"}},
		{"genres only", `["Drama"]`, nil, []string{"DRAMA"}},
		{"no genres keeps tags", `[]`, []string{"PERSONAL"}, []string{"PERSONAL"}},
	} {
		t.Run(tc.name, func(t *testing.T) {
			stubTVMazeOK(t, `{"id": 123, "genres": `+tc.genres+`}`)
			show := core.MediaItem{Type: core.MediaTypeTV, ID: "tt2000000", TvmazeID: ptr(uint64(123)), Tags: &tc.tags}
			if tc.tags == nil {
				show.Tags = nil
			}

			catalogue.RefreshShowTVMaze(context.Background(), &show)

			require.Equal(t, tc.want, derefTags(show.Tags))
		})
	}
}

func TestRefreshShowTVMazeSeasonsAndAirdates(t *testing.T) {
	for _, tc := range []struct {
		name     string
		tvmazeID uint64
		item     core.MediaItem
		details  string
		check    func(*testing.T, *core.MediaItem)
	}{
		{
			name:     "multiple aired seasons track the newest air date",
			tvmazeID: 7711,
			item:     core.MediaItem{Type: core.MediaTypeTV, ID: "tt2000013"},
			details: `{"id": 7711, "status": "Running", "_embedded": {"seasons": [
				{"number": 1, "premiereDate": "2020-01-01", "endDate": "2020-03-01"},
				{"number": 2, "premiereDate": "2024-01-01", "endDate": "2024-03-01"}
			]}}`,
			check: func(t *testing.T, show *core.MediaItem) {
				require.Equal(t, uint32(2), *show.TotalUnits)
				require.Equal(t, "2024-03-01", *show.LastAirDate)
			},
		},
		{
			name:     "aired upcoming season clears the next release",
			tvmazeID: 456,
			item: core.MediaItem{Type: core.MediaTypeTV, ID: "tt2000014", TotalUnits: ptr(uint32(1)),
				NextReleaseUnit: ptr(uint32(2)), NextReleaseDate: ptr("2025-01-01")},
			details: `{"id": 456, "status": "Running", "_embedded": {
				"previousepisode": {"airdate": "2025-03-01"},
				"seasons": [
					{"number": 1, "premiereDate": "2024-01-01"},
					{"number": 2, "premiereDate": "2025-01-01", "endDate": "2025-03-01"}
				]
			}}`,
			check: func(t *testing.T, show *core.MediaItem) {
				require.Equal(t, uint32(2), *show.TotalUnits)
				require.Nil(t, show.NextReleaseUnit, "NextReleaseUnit must be cleared when the upcoming season has aired")
				require.Nil(t, show.NextReleaseDate, "NextReleaseDate must be cleared when the upcoming season has aired")
				require.Equal(t, "2025-03-01", *show.LastAirDate)
			},
		},
		{
			name:     "ended show falls back to its ended date",
			tvmazeID: 789,
			item:     core.MediaItem{Type: core.MediaTypeTV, ID: "tt2000015", Status: statusPtr(core.MediaStatusEnded)},
			details:  `{"id": 789, "status": "Ended", "ended": "2024-12-15"}`,
			check: func(t *testing.T, show *core.MediaItem) {
				require.Equal(t, "2024-12-15", *show.LastAirDate)
			},
		},
	} {
		t.Run(tc.name, func(t *testing.T) {
			show := tc.item
			show.TvmazeID = ptr(tc.tvmazeID)
			stubHTTPClient(t, func(req *http.Request) *http.Response {
				if strings.Contains(req.URL.String(), "shows/"+strconv.FormatUint(tc.tvmazeID, 10)) {
					return jsonResponse(http.StatusOK, tc.details)
				}
				return jsonResponse(http.StatusNotFound, `{}`)
			})
			require.True(t, catalogue.RefreshShowTVMaze(context.Background(), &show))
			tc.check(t, &show)
		})
	}
}

func TestRefreshShowTVMazePinsStartedPremiereUntilWatchedStateChanges(t *testing.T) {
	today := time.Now().UTC().Format(time.DateOnly)
	premiereDate := time.Now().UTC().AddDate(0, 0, -1).Format(time.DateOnly)
	futureDate := time.Now().UTC().AddDate(0, 0, 10).Format(time.DateOnly)
	stubTVMazeOK(t, `{
		"id": 8811,
		"status": "Running",
		"_embedded": {"seasons": [
			{"number": 1, "premiereDate": "`+premiereDate+`"},
			{"number": 2, "premiereDate": "`+futureDate+`"}
		]}
	}`)

	show := core.MediaItem{
		ID:              "tt1000001",
		Title:           "Premiere Transition",
		TvmazeID:        ptr(uint64(8811)),
		Type:            core.MediaTypeTV,
		NextReleaseUnit: ptr(uint32(1)),
		NextReleaseDate: ptr(premiereDate),
	}
	newTestStorage(t)
	storage.SaveItem(show)
	before := core.CloneMediaItem(show)
	catalogue.RefreshShowTVMaze(context.Background(), &show)
	require.Equal(t, uint32(1), *show.TotalUnits)
	require.Equal(t, uint32(1), *show.PremiereStartedSeason)
	require.Equal(t, premiereDate, *show.PremiereStartedDate)
	require.Equal(t, uint32(2), *show.NextReleaseUnit)
	require.Equal(t, futureDate, *show.NextReleaseDate)
	require.Equal(t, today, time.Now().UTC().Format(time.DateOnly))

	require.True(t, storage.UpdateItemTVMazeMetadata(before, show))
	persisted := storage.GetItem(show.ID)
	require.NotNil(t, persisted)
	require.Equal(t, uint32(1), *persisted.PremiereStartedSeason)
	require.Equal(t, premiereDate, *persisted.PremiereStartedDate)

	season := uint32(1)
	require.NoError(t, storage.SetProgress(show.ID, core.SetProgressPayload{Progress: &season}))
	updated := storage.GetItem(show.ID)
	require.NotNil(t, updated)
	require.Nil(t, updated.PremiereStartedSeason)
	require.Nil(t, updated.PremiereStartedDate)

	updated.PremiereStartedSeason = ptr(uint32(2))
	updated.PremiereStartedDate = ptr(premiereDate)
	storage.SaveItem(*updated)
	require.NoError(t, storage.ClearProgress(show.ID))
	updated = storage.GetItem(show.ID)
	require.NotNil(t, updated)
	require.Nil(t, updated.PremiereStartedSeason)
	require.Nil(t, updated.PremiereStartedDate)
}

func TestRefreshShowTVMazeRequiresWatchedTotalUnitsForReturningPremiere(t *testing.T) {
	premiereDate := time.Now().UTC().AddDate(0, 0, -1).Format(time.DateOnly)
	stubTVMazeOK(t, `{
		"id": 8812,
		"status": "Running",
		"_embedded": {"seasons": [
			{"number": 1, "premiereDate": "2020-01-01"},
			{"number": 2, "premiereDate": "`+premiereDate+`"}
		]}
	}`)

	makeReturningShow := func(watched *uint32) core.MediaItem {
		return core.MediaItem{
			ID:              "tt1000002",
			Title:           "Returning Gate",
			TvmazeID:        ptr(uint64(8812)),
			Type:            core.MediaTypeTV,
			Progress:        watched,
			TotalUnits:      ptr(uint32(1)),
			NextReleaseUnit: ptr(uint32(2)),
			NextReleaseDate: ptr(premiereDate),
		}
	}

	unwatched := makeReturningShow(nil)
	catalogue.RefreshShowTVMaze(context.Background(), &unwatched)
	require.Nil(t, unwatched.PremiereStartedSeason,
		"an unwatched returning season must not become a started premiere")
	require.Nil(t, unwatched.PremiereStartedDate)

	lastSeason := uint32(1)
	watched := makeReturningShow(&lastSeason)
	catalogue.RefreshShowTVMaze(context.Background(), &watched)
	require.NotNil(t, watched.PremiereStartedSeason)
	require.Equal(t, uint32(2), *watched.PremiereStartedSeason)
	require.Equal(t, premiereDate, *watched.PremiereStartedDate)
}

func TestRefreshShowTVMazeCompletionOnHTTPStatus(t *testing.T) {
	for _, tc := range []struct {
		name          string
		statusCode    int
		wantCompleted bool
	}{
		{name: "lookup 404 marks the show checked", statusCode: http.StatusNotFound, wantCompleted: true},
		{name: "lookup 5xx stays eligible for retry", statusCode: http.StatusInternalServerError},
	} {
		t.Run(tc.name, func(t *testing.T) {
			stubHTTPClient(t, func(*http.Request) *http.Response {
				return jsonResponse(tc.statusCode, `{}`)
			})
			show := core.MediaItem{Type: core.MediaTypeTV, ID: "tt1000023"}
			changed, completed := catalogue.RefreshShowTVMazeStatus(context.Background(), &show)
			require.False(t, changed)
			require.Equal(t, tc.wantCompleted, completed)
			require.Equal(t, tc.wantCompleted, show.LastCheckedAt != nil)
		})
	}
}

func TestRefreshShowTVMazeRateLimit429(t *testing.T) {
	previousSleep := catalogue.TvmazeSleep
	catalogue.TvmazeSleep = func(context.Context, time.Duration) {}
	t.Cleanup(func() { catalogue.TvmazeSleep = previousSleep })
	stubHTTPClient(t, func(*http.Request) *http.Response {
		return jsonResponse(http.StatusTooManyRequests, `{"message": "Too Many Requests"}`)
	})

	show := core.MediaItem{
		Type: core.MediaTypeTV, ID: "tt1000021", Title: "Rate Limited"}
	require.False(t, catalogue.RefreshShowTVMaze(context.Background(), &show))
	require.Nil(t, show.TvmazeID)
}

func TestRefreshShowTVMazeSkipsMovies(t *testing.T) {
	movie := core.MediaItem{
		ID:    "tt1000026",
		Title: "Skip Movie",
		Type:  core.MediaTypeMovie,
	}
	require.False(t, catalogue.RefreshShowTVMaze(context.Background(), &movie))
	require.Nil(t, movie.TvmazeID)
}

func TestTVMazeClientDirectLookupAndDetails(t *testing.T) {
	client := catalogue.NewTVMazeClient(&http.Client{
		Transport: roundTripFunc(func(req *http.Request) *http.Response {
			switch {
			case strings.Contains(req.URL.String(), "lookup"):
				return jsonResponse(http.StatusOK, `{"id": 1234, "status": "Running"}`)
			case strings.Contains(req.URL.String(), "shows/1234"):
				return jsonResponse(http.StatusOK, `{"id": 1234, "name": "Client Test MediaItem"}`)
			default:
				return jsonResponse(http.StatusNotFound, `{}`)
			}
		}),
	})

	lookup, code, err := client.LookupShow(t.Context(), "tt2000016")
	require.NoError(t, err)
	require.Equal(t, http.StatusOK, code)
	require.Equal(t, uint64(1234), lookup.ID)

	details, code, err := client.GetShowDetails(t.Context(), 1234)
	require.NoError(t, err)
	require.Equal(t, http.StatusOK, code)
	require.Equal(t, uint64(1234), details.ID)
}

func TestRefreshShowTVMazeReopenOnNewEpisodes(t *testing.T) {
	for _, tc := range []struct {
		name          string
		markedWatched time.Time
		lastAirDate   string
		status        *string
		wantChanged   bool
		wantProgress  uint32
		wantCompleted bool
	}{
		{"reopens season when new episodes aired", time.Date(2026, 6, 20, 12, 0, 0, 0, time.UTC), "2026-06-17", nil, true, 2, false},
		{"keeps watched state when nothing aired since", time.Date(2026, 8, 20, 12, 0, 0, 0, time.UTC), "2026-08-15", ptr("Running"), false, 3, true},
	} {
		t.Run(tc.name, func(t *testing.T) {
			stubTVMazeOK(t, `{"id":9001,"status":"Running","_embedded":{"previousepisode":{"airdate":"2026-08-15"},"seasons":[{"number":3,"premiereDate":"2026-04-01","endDate":"`+tc.lastAirDate+`"}]}}`)
			show := core.MediaItem{
				ID: "tt9001", Title: tc.name, Type: core.MediaTypeTV,
				TvmazeID: ptr(uint64(9001)), Progress: ptr(uint32(3)), TotalUnits: ptr(uint32(3)),
				CompletedAt: &tc.markedWatched, LastAirDate: ptr(tc.lastAirDate), Status: tc.status,
			}
			require.Equal(t, tc.wantChanged, catalogue.RefreshShowTVMaze(context.Background(), &show))
			require.Equal(t, tc.wantProgress, *show.Progress)
			require.Equal(t, tc.wantCompleted, show.IsCompleted())
			require.Equal(t, tc.wantCompleted, show.CompletedAt != nil)
			require.Equal(t, "2026-08-15", *show.LastAirDate)
		})
	}
}

// The single-item refresh (a create, or POST /items/{id}/refresh) looks the
// season owner up on its own, so it needs the same gate as the batch scan:
// writing fields the loader ignores reported an update that never persisted.
func TestRefreshShowTVMazeLeavesWatchOrderOwnedFieldsAlone(t *testing.T) {
	newTestStorage(t)
	require.NoError(t, app.SaveWatchOrderRecord(core.GetBaseDir(), watchorder.WatchOrderRecord{
		AniListID: 780, WatchlistID: "tt9301", Title: "Single Owned Anime",
		Items: []watchorder.WatchOrderStoredEntry{
			watchorder.EntryFromNode(watchorder.WatchOrderNode{ID: 7801, TitleEnglish: "Single Owned Anime",
				Format: anilist.MediaFormatTv, Status: anilist.MediaStatusFinished, StartDate: "2024-01-01"},
				watchorder.WatchOrderSectionMain, 0, false, "tt9301"),
			watchorder.EntryFromNode(watchorder.WatchOrderNode{ID: 7802, TitleEnglish: "Single Owned Anime Season 2",
				Format: anilist.MediaFormatTv, Status: anilist.MediaStatusFinished, StartDate: "2025-01-01"},
				watchorder.WatchOrderSectionMain, 0, false, ""),
		},
	}))
	markedWatched := time.Date(2025, 4, 1, 0, 0, 0, 0, time.UTC)
	show := core.MediaItem{
		ID: "tt9301", Title: "Single Owned Anime", Type: core.MediaTypeTV, AddedAt: time.Now().UTC(),
		TvmazeID: ptr(uint64(9301)), Tags: ptr([]string{core.AnimeTag}),
		Progress: ptr(uint32(2)), TotalUnits: ptr(uint32(2)),
		CompletedAt: &markedWatched, Status: statusPtr(core.MediaStatusEnded), LastAirDate: ptr("2025-03-01"),
		Genres: &[]string{"Drama"},
	}
	stubTVMazeOK(t, `{"id":9301,"status":"Running","genres":["Fantasy"],
		"_embedded":{"previousepisode":{"airdate":"2025-06-05"},
		"seasons":[{"number":1,"premiereDate":"2024-01-01","endDate":"2024-03-01"},
		{"number":2,"premiereDate":"2025-01-01","endDate":"2025-03-20"}]}}`)

	require.True(t, catalogue.RefreshShowTVMaze(context.Background(), &show))
	require.Equal(t, "Ended", lo.FromPtr(show.Status),
		"the single-item refresh must not write a status the loader drops")
	require.Equal(t, uint32(2), lo.FromPtr(show.Progress))
	require.NotNil(t, show.CompletedAt, "TVMaze's air date must not reopen a watch-order-owned show")
	require.Equal(t, "2025-03-01", lo.FromPtr(show.LastAirDate))
	require.Equal(t, []string{"Fantasy"}, lo.FromPtr(show.Genres),
		"a field TVMaze does own is still applied")
}

// Only fields the provider changed are written; a provider that drops its
// upcoming season still clears the fields it owns.
func TestMergeTVMazeMetadataWritesOnlyProviderChanges(t *testing.T) {
	baseline := core.MediaItem{
		ID: "tt9200", Type: core.MediaTypeTV, Title: "Armed Anime",
		Status: statusPtr(core.MediaStatusRunning), NextReleaseDate: ptr("2026-12-01"), NextReleaseUnit: ptr(uint32(3)),
		Synopsis: ptr("old synopsis"), Genres: &[]string{"Drama"},
	}
	current := core.CloneMediaItem(baseline)
	// AniList armed the next season while TVMaze was being queried.
	current.Status = statusPtr(core.MediaStatusUpcoming)
	current.NextReleaseDate = ptr("2027-01-15")
	current.NextReleaseUnit = ptr(uint32(4))

	refreshed := core.CloneMediaItem(baseline)
	require.False(t, storage.MergeTVMazeMetadata(&current, baseline, refreshed))
	require.Equal(t, "Upcoming", *current.Status)
	require.Equal(t, "2027-01-15", *current.NextReleaseDate)
	require.Equal(t, uint32(4), *current.NextReleaseUnit)

	// The provider now reports no upcoming season, so its own fields are cleared.
	refreshed.NextReleaseDate = nil
	refreshed.NextReleaseUnit = nil
	storage.MergeTVMazeMetadata(&current, baseline, refreshed)
	require.Nil(t, current.NextReleaseDate)
	require.Nil(t, current.NextReleaseUnit)
	require.Equal(t, "Upcoming", *current.Status, "a field the provider did not change is left alone")
}

// The JSONL store keeps provider metadata in the TVMaze sidecar instead of the
// journal, so a field the merge drops is dropped for good: the next load overlays
// the sidecar back over the item.
func TestTVMazeSynopsisOnlyChangeIsPersisted(t *testing.T) {
	store := setupEventStoreTest(t)
	storage.SaveItem(core.MediaItem{ID: "tt9200100", Title: "Synopsis Only", Type: core.MediaTypeTV,
		TvmazeID: ptr(uint64(9200)), Synopsis: ptr("Old synopsis")})
	stubTVMazeOK(t, `{"id":9200,"status":"Running","summary":"<p>New plot.</p>",`+
		`"_embedded":{"seasons":[{"number":1,"premiereDate":"2020-01-01","endDate":"2020-03-01"}]}}`)

	updated, failures := catalogue.CheckAllShowsReport(context.Background(), core.GetBaseDir(),
		core.TriggerUpdatesPayload{Force: ptr(true)})
	require.Empty(t, failures)
	require.Equal(t, 1, updated)
	require.Equal(t, "New plot.", lo.FromPtr(storage.GetItem("tt9200100").Synopsis))

	// A restart (or a Git-sync reload) replays the journal and overlays the sidecar.
	store.InvalidateCache()
	require.Equal(t, "New plot.", lo.FromPtr(storage.GetItem("tt9200100").Synopsis),
		"the provider synopsis must survive a reload of the derived metadata")
}

func TestRefreshShowTVMazeUnwatchedTracking(t *testing.T) {
	premiereDate := time.Now().UTC().AddDate(0, 0, -1).Format(time.DateOnly)
	futureDate := time.Now().UTC().AddDate(0, 0, 21).Format(time.DateOnly)
	body := `{"id": 8813, "status": "Running", "_embedded": {"seasons": [{"number": 5, "premiereDate": "2024-01-01", "endDate": "2024-03-01"},{"number": 6, "premiereDate": "` + premiereDate + `"},{"number": 7, "premiereDate": "` + futureDate + `"}]}}`

	for _, tc := range []struct {
		name  string
		track *bool
	}{
		{"tracked pins aired premiere", ptr(true)},
		{"untracked stays unpinned", nil},
	} {
		t.Run(tc.name, func(t *testing.T) {
			stubTVMazeOK(t, body)
			show := core.MediaItem{
				ID: "tt1000013", Title: tc.name, Type: core.MediaTypeTV, TvmazeID: ptr(uint64(8813)),
				TotalUnits: ptr(uint32(5)), NextReleaseUnit: ptr(uint32(6)),
				NextReleaseDate: ptr(premiereDate), TrackNextSeason: tc.track,
			}
			require.True(t, catalogue.RefreshShowTVMaze(context.Background(), &show))
			if tc.track != nil {
				require.Equal(t, uint32(6), *show.PremiereStartedSeason)
				require.Equal(t, premiereDate, *show.PremiereStartedDate)
				require.Equal(t, uint32(7), *show.NextReleaseUnit)
				require.Equal(t, futureDate, *show.NextReleaseDate)
				return
			}
			require.Nil(t, show.PremiereStartedSeason)
		})
	}
}
