package watchlist

import (
	"context"
	"fmt"
	"io"
	"net/http"
	"net/http/httptest"
	"strings"
	"sync"
	"testing"
	"time"

	"github.com/actions-bot-builder/dotfiles/watchlistd/anilist"
	app "github.com/actions-bot-builder/dotfiles/watchlistd/app"
	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	storage "github.com/actions-bot-builder/dotfiles/watchlistd/storage"
	watchorder "github.com/actions-bot-builder/dotfiles/watchlistd/watchorder"
	"github.com/samber/lo"
	"github.com/stretchr/testify/require"
)

func TestAniListRetryDelayReadsRateLimitHeaders(t *testing.T) {
	header := http.Header{}
	header.Set("Retry-After", "2")
	require.InDelta(t, 2.0, watchorder.AniListRetryDelay(header, 0).Seconds(), 0.3)

	header = http.Header{}
	header.Set("X-RateLimit-Reset", fmt.Sprintf("%d", time.Now().Add(3*time.Second).Unix()))
	require.Greater(t, watchorder.AniListRetryDelay(header, 0), 2*time.Second)

	// Without headers the delay backs off exponentially.
	require.GreaterOrEqual(t, watchorder.AniListRetryDelay(http.Header{}, 1), 10*time.Second)
}

func TestAniListTransportRetriesRateLimitedRequests(t *testing.T) {
	var mu sync.Mutex
	attempts := 0
	server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		mu.Lock()
		attempts++
		attempt := attempts
		mu.Unlock()
		w.Header().Set("Content-Type", "application/json")
		if attempt == 1 {
			w.Header().Set("Retry-After", "1")
			w.WriteHeader(http.StatusTooManyRequests)
			_, _ = w.Write([]byte(`{"errors":[{"message":"Too Many Requests."}]}`))
			return
		}
		_, _ = w.Write([]byte(`{"data":{"ok":true}}`))
	}))
	t.Cleanup(server.Close)

	client := watchorder.NewAniListHTTPClient(time.Millisecond, 2)
	response, err := client.Post(server.URL, "application/json", strings.NewReader(`{"query":"{}"}`))
	require.NoError(t, err)
	defer func() { _ = response.Body.Close() }()
	require.Equal(t, http.StatusOK, response.StatusCode)
	require.Equal(t, 2, attempts, "the rate-limited request must be retried once")
}

func TestAniListTransportReportsRateLimitExhaustion(t *testing.T) {
	server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		w.Header().Set("Retry-After", "1")
		w.WriteHeader(http.StatusTooManyRequests)
		_, _ = w.Write([]byte(`{"errors":[{"message":"Too Many Requests."}]}`))
	}))
	t.Cleanup(server.Close)

	client := watchorder.NewAniListHTTPClient(time.Millisecond, 1)
	response, err := client.Post(server.URL, "application/json", strings.NewReader(`{}`))
	if response != nil {
		_ = response.Body.Close()
	}
	require.ErrorIs(t, err, core.ErrAniListRateLimited)
}

func TestAniListTransportSpacesRequests(t *testing.T) {
	var mu sync.Mutex
	var seen []time.Time
	server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		mu.Lock()
		seen = append(seen, time.Now())
		mu.Unlock()
		_, _ = w.Write([]byte(`{"data":{}}`))
	}))
	t.Cleanup(server.Close)

	client := watchorder.NewAniListHTTPClient(60*time.Millisecond, 0)
	for i := 0; i < 3; i++ {
		response, err := client.Post(server.URL, "application/json", strings.NewReader(`{}`))
		require.NoError(t, err)
		_ = response.Body.Close()
	}

	mu.Lock()
	defer mu.Unlock()
	require.Len(t, seen, 3)
	require.GreaterOrEqual(t, seen[2].Sub(seen[0]), 100*time.Millisecond,
		"requests must be spaced by the shared interval")
}

func TestAniListFetchRetriesThroughTheSharedPacer(t *testing.T) {
	first := time.Now().Add(48 * time.Hour).Unix()
	fixture := airingScheduleFixtureJSON(first)
	var mu sync.Mutex
	attempts := 0
	server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		mu.Lock()
		attempts++
		attempt := attempts
		mu.Unlock()
		w.Header().Set("Content-Type", "application/json")
		if attempt == 1 {
			w.Header().Set("Retry-After", "1")
			w.WriteHeader(http.StatusTooManyRequests)
			_, _ = w.Write([]byte(`{"errors":[{"message":"Too Many Requests."}]}`))
			return
		}
		_, _ = w.Write([]byte(fixture))
	}))
	t.Cleanup(server.Close)

	client := watchorder.NewAniListClient(server.URL, watchorder.NewAniListHTTPClient(time.Millisecond, 3))
	schedule, err := client.FetchAiringSchedule(context.Background(), 213805, "")
	require.NoError(t, err)
	require.NotNil(t, schedule)
	require.Equal(t, 7, schedule.Next.Episode)
}

func TestAniListPacerAdoptsTheReportedWindow(t *testing.T) {
	// AniList states its window on every response: 30 a minute while degraded,
	// 90 otherwise, and the pacer must follow it without ever going under the
	// burst limiter's spacing.
	require.Equal(t, 2*time.Second, watchorder.AniListIntervalForLimit(30))
	require.Equal(t, time.Second, watchorder.AniListIntervalForLimit(600), "the burst limiter caps the rate")
	require.Equal(t, time.Second, watchorder.AniListIntervalForLimit(90))

	pacer := watchorder.NewAniListPacer(2 * time.Second)
	header := http.Header{}
	header.Set("X-RateLimit-Limit", "600")
	header.Set("X-RateLimit-Remaining", "500")
	header.Set("X-RateLimit-Reset", fmt.Sprintf("%d", time.Now().Add(50*time.Second).Unix()))
	pacer.Observe(header)
	pacer.Mu.Lock()
	require.Equal(t, time.Second, pacer.Interval)
	pacer.Mu.Unlock()

	// Nearly spent: what is left is spread over the rest of the window instead of
	// being spent in one burst that lands in a 429 timeout.
	header.Set("X-RateLimit-Remaining", "2")
	header.Set("X-RateLimit-Reset", fmt.Sprintf("%d", time.Now().Add(40*time.Second).Unix()))
	pacer.Observe(header)
	pacer.Mu.Lock()
	require.GreaterOrEqual(t, pacer.Interval, 15*time.Second)
	pacer.Mu.Unlock()

	header.Set("X-RateLimit-Remaining", "0")
	header.Set("X-RateLimit-Reset", fmt.Sprintf("%d", time.Now().Add(30*time.Second).Unix()))
	pacer.Observe(header)
	pacer.Mu.Lock()
	require.Greater(t, time.Until(pacer.Next), 20*time.Second)
	pacer.Mu.Unlock()
}

func TestAiringScheduleIsFetchedOncePerCacheWindow(t *testing.T) {
	var mu sync.Mutex
	requests := 0
	server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		mu.Lock()
		requests++
		mu.Unlock()
		w.Header().Set("Content-Type", "application/json")
		_, _ = w.Write([]byte(airingScheduleFixtureJSON(time.Now().Add(48 * time.Hour).Unix())))
	}))
	t.Cleanup(server.Close)

	client := watchorder.NewAniListClient(server.URL, watchorder.NewAniListHTTPClient(time.Millisecond, 1))
	first, err := client.FetchAiringSchedule(context.Background(), 213805, "")
	require.NoError(t, err)
	require.NotNil(t, first)

	// Opening the same card again is served from the cache: no AniList request.
	second, err := client.FetchAiringSchedule(context.Background(), 213805, "")
	require.NoError(t, err)
	require.NotNil(t, second)
	mu.Lock()
	require.Equal(t, 1, requests)
	mu.Unlock()

	// The cached answer is a copy: a caller merging into it cannot corrupt the
	// entry the next caller receives.
	second.Upcoming = nil
	third, err := client.FetchAiringSchedule(context.Background(), 213805, "")
	require.NoError(t, err)
	require.NotEmpty(t, third.Upcoming)
}

func TestLatestAiringEntryPrefersTheNewestReleasedSeason(t *testing.T) {
	record := watchorder.WatchOrderRecord{Items: []watchorder.WatchOrderStoredEntry{
		watchorder.EntryFromNode(watchorder.WatchOrderNode{ID: 186497, TitleEnglish: "Example Series A",
			Format: anilist.MediaFormatTv, Status: anilist.MediaStatusFinished, StartDate: "2026-04-02"},
			watchorder.WatchOrderSectionMain, 0, false, ""),
		watchorder.EntryFromNode(watchorder.WatchOrderNode{ID: 213805, TitleEnglish: "Example Series A Season 2",
			Format: anilist.MediaFormatTv, Status: anilist.MediaStatusReleasing, StartDate: "2026-10-01"},
			watchorder.WatchOrderSectionMain, 0, false, ""),
		// A not-yet-released season is not the one to check for episodes.
		watchorder.EntryFromNode(watchorder.WatchOrderNode{ID: 300000, TitleEnglish: "Example Series A Season 3",
			Format: anilist.MediaFormatTv, Status: anilist.MediaStatusReleasing, StartDate: "2099-01-01"},
			watchorder.WatchOrderSectionMain, 0, false, ""),
		watchorder.EntryFromNode(watchorder.WatchOrderNode{ID: 166742, TitleEnglish: "Example Series A",
			Format: anilist.MediaFormatManga, Status: anilist.MediaStatusReleasing, StartDate: "2018-05-04"},
			watchorder.WatchOrderSectionReading, 0, false, ""),
	}}

	node, ok := watchorder.LatestAiringEntry(record)
	require.True(t, ok)
	require.Equal(t, uint64(213805), node.ID)
	require.Equal(t, uint32(2), watchorder.ParseSeasonNumber(node.DisplayTitle()))

	finished := watchorder.WatchOrderRecord{Items: []watchorder.WatchOrderStoredEntry{
		watchorder.EntryFromNode(watchorder.WatchOrderNode{ID: 1, TitleEnglish: "Old Show", Format: anilist.MediaFormatTv,
			Status: anilist.MediaStatusFinished, StartDate: "2010-01-01"}, watchorder.WatchOrderSectionMain, 0, false, ""),
	}}
	_, ok = watchorder.LatestAiringEntry(finished)
	require.False(t, ok)
}

func TestLatestAiringSeasonNeedsASeriesSeasonOnTheAir(t *testing.T) {
	// A finished show, a releasing film, a releasing manga and an announced
	// season are all "not airing" as far as the season the viewer is on goes.
	record := watchorder.WatchOrderRecord{Items: []watchorder.WatchOrderStoredEntry{
		watchorder.EntryFromNode(watchorder.WatchOrderNode{ID: 1, TitleEnglish: "Show", Format: anilist.MediaFormatTv,
			Status: anilist.MediaStatusFinished, StartDate: "2022-10-12"}, watchorder.WatchOrderSectionMain, 0, false, ""),
		watchorder.EntryFromNode(watchorder.WatchOrderNode{ID: 2, TitleEnglish: "Show Movie", Format: anilist.MediaFormatMovie,
			Status: anilist.MediaStatusReleasing, StartDate: "2026-09-19"}, watchorder.WatchOrderSectionMain, 0, false, ""),
		watchorder.EntryFromNode(watchorder.WatchOrderNode{ID: 3, TitleEnglish: "Show", Format: anilist.MediaFormatManga,
			Status: anilist.MediaStatusReleasing, StartDate: "2018-12-03"}, watchorder.WatchOrderSectionReading, 0, false, ""),
		watchorder.EntryFromNode(watchorder.WatchOrderNode{ID: 4, TitleEnglish: "Show Season 2", Format: anilist.MediaFormatTv,
			Status: anilist.MediaStatusNotYetReleased, StartDate: "2026-01-01"}, watchorder.WatchOrderSectionMain, 0, false, ""),
	}}
	_, airing := watchorder.LatestAiringSeason(record)
	require.False(t, airing)

	// An announced season whose start date is in the future is not airing either,
	// and does not shadow the season actually running.
	record.Items = append(record.Items,
		watchorder.EntryFromNode(watchorder.WatchOrderNode{ID: 5, TitleEnglish: "Show Season 3", Format: anilist.MediaFormatTv,
			Status: anilist.MediaStatusReleasing, StartDate: "2099-01-01"}, watchorder.WatchOrderSectionMain, 0, false, ""),
		watchorder.EntryFromNode(watchorder.WatchOrderNode{ID: 6, TitleEnglish: "Show Season 2", Format: anilist.MediaFormatTv,
			Status: anilist.MediaStatusReleasing, StartDate: "2026-10-01"}, watchorder.WatchOrderSectionMain, 0, false, ""))
	node, airing := watchorder.LatestAiringSeason(record)
	require.True(t, airing)
	require.Equal(t, uint64(6), node.ID)
}

// Example Series C's next cour is announced for a 2027-01-01 premiere. Nothing
// about the stored record changes on that day except that the date is no longer
// in the future, so the item has to be armed while it waits and reopened when
// the season finally airs — otherwise it never notifies.
func TestUpcomingSeasonIsArmedAndReopenedWhenItPremieres(t *testing.T) {
	seasonThree := watchorder.EntryFromNode(watchorder.WatchOrderNode{ID: 1,
		TitleEnglish: "Example Series C Season 3",
		Format:       "TV", Status: anilist.MediaStatusFinished, StartDate: "2026-07-04"},
		watchorder.WatchOrderSectionMain, 0, false, "")
	next := watchorder.EntryFromNode(watchorder.WatchOrderNode{ID: 217434,
		TitleEnglish: "Example Series C Season 3 Part 2",
		Format:       "TV", Status: anilist.MediaStatusNotYetReleased, StartDate: "2027-01-01"},
		watchorder.WatchOrderSectionMain, 0, false, "")
	record := watchorder.WatchOrderRecord{AniListID: 39535, WatchlistID: "test:series-c",
		Title: "Example Series C",
		Items: []watchorder.WatchOrderStoredEntry{seasonThree, next}}

	item := core.MediaItem{
		ID: "test:series-c", Type: core.MediaTypeTV, Title: "Example Series C",
		Progress: ptr(uint32(3)), TotalUnits: ptr(uint32(3)), Status: ptr(string(core.MediaStatusRunning)),
	}

	// The wait is armed from the record even though the item arrived unarmed:
	// the season was announced before this daemon looked at the title.
	require.True(t, watchorder.ArmUpcomingRelease(&item, record, "2026-11-10"))
	require.NotNil(t, item.NextReleaseDate)
	require.Equal(t, "2027-01-01", *item.NextReleaseDate)
	require.NotNil(t, item.NextReleaseUnit)
	require.Equal(t, uint32(4), *item.NextReleaseUnit)
	require.True(t, core.WantsNextSeason(&item))
	require.Equal(t, string(core.MediaStatusUpcoming), *item.Status)
	require.False(t, watchorder.ArmUpcomingRelease(&item, record, "2026-11-10"), "arming is idempotent")

	// The date is still in the future: nothing premieres.
	require.False(t, watchorder.ApplyTrackedSeasonPremiere(&item, record, "2026-11-10"))
	require.Equal(t, string(core.MediaStatusUpcoming), *item.Status)

	// The date passed but AniList still has the season unreleased (a delay):
	// the wait keeps its date and nothing is announced yet.
	require.False(t, watchorder.ApplyTrackedSeasonPremiere(&item, record, "2027-01-02"))
	require.NotNil(t, item.NextReleaseDate)

	// The season is on the air now.
	record.Items[1].Status = anilist.MediaStatusReleasing
	require.True(t, watchorder.ApplyTrackedSeasonPremiere(&item, record, "2027-01-08"))
	require.NotNil(t, item.PremiereStartedSeason)
	require.Equal(t, uint32(4), *item.PremiereStartedSeason)
	require.NotNil(t, item.PremiereStartedDate)
	require.Equal(t, "2027-01-01", *item.PremiereStartedDate)
	require.Equal(t, uint32(4), *item.TotalUnits, "the new season is the latest one")
	require.Nil(t, item.NextReleaseDate)
	require.Nil(t, item.NextReleaseUnit)
	require.True(t, core.WantsNextSeason(&item), "tracking stays on for the season after")
	require.Equal(t, string(core.MediaStatusAiring), *item.Status)

	// The premiere is announced once, not on every later pass, and the season
	// after it is not announced while this one is still unwatched.
	require.False(t, watchorder.ApplyTrackedSeasonPremiere(&item, record, "2027-02-01"))
	require.False(t, watchorder.ArmUpcomingRelease(&item, record, "2027-02-01"))
	require.Nil(t, item.NextReleaseDate)
}

func TestUpcomingReleaseIsNotArmedForUntouchedButCanBeArmedWhileBehind(t *testing.T) {
	record := watchorder.WatchOrderRecord{Items: []watchorder.WatchOrderStoredEntry{
		watchorder.EntryFromNode(watchorder.WatchOrderNode{ID: 1, TitleEnglish: "Show", Format: anilist.MediaFormatTv,
			Status: anilist.MediaStatusFinished, StartDate: "2024-01-01"}, watchorder.WatchOrderSectionMain, 0, false, ""),
		watchorder.EntryFromNode(watchorder.WatchOrderNode{ID: 2, TitleEnglish: "Show Season 2", Format: anilist.MediaFormatTv,
			Status: anilist.MediaStatusFinished, StartDate: "2025-01-01"}, watchorder.WatchOrderSectionMain, 0, false, ""),
		watchorder.EntryFromNode(watchorder.WatchOrderNode{ID: 3, TitleEnglish: "Show Season 3", Format: anilist.MediaFormatTv,
			Status: anilist.MediaStatusNotYetReleased, StartDate: "2027-01-01"}, watchorder.WatchOrderSectionMain, 0, false, ""),
	}}

	neverStarted := core.MediaItem{ID: "tt_untouched", Type: core.MediaTypeTV, Status: ptr(string(core.MediaStatusRunning))}
	require.False(t, watchorder.ArmUpcomingRelease(&neverStarted, record, "2026-11-10"))
	require.Nil(t, neverStarted.NextReleaseDate)

	behind := core.MediaItem{ID: "tt_behind", Type: core.MediaTypeTV, Progress: ptr(uint32(1)),
		TotalUnits: ptr(uint32(2)), Status: ptr(string(core.MediaStatusRunning))}
	require.True(t, watchorder.ArmUpcomingRelease(&behind, record, "2026-11-10"))
	require.Equal(t, "2027-01-01", *behind.NextReleaseDate)

	// Related movies are calendar releases too, but are not given a season number.
	movieOnly := watchorder.WatchOrderRecord{Items: []watchorder.WatchOrderStoredEntry{
		watchorder.EntryFromNode(watchorder.WatchOrderNode{ID: 9, TitleEnglish: "Show Movie", Format: anilist.MediaFormatMovie,
			Status: anilist.MediaStatusNotYetReleased, StartDate: "2027-05-01"}, watchorder.WatchOrderSectionMain, 0, false, ""),
	}}
	upToDate := core.MediaItem{ID: "tt_uptodate", Type: core.MediaTypeTV, Progress: ptr(uint32(2)),
		TotalUnits: ptr(uint32(2)), Status: ptr(string(core.MediaStatusRunning))}
	require.True(t, watchorder.ArmUpcomingRelease(&upToDate, movieOnly, "2026-11-10"))
	require.Equal(t, "2027-05-01", *upToDate.NextReleaseDate)
	require.NotNil(t, upToDate.NextReleaseUnit)
	require.Zero(t, *upToDate.NextReleaseUnit)
}

// The airing state derived by this check must survive a cache reload/restart.
func TestLatestSeasonAiringStateSurvivesACacheReload(t *testing.T) {
	store := setupEventStoreTest(t)
	baseDir := core.GetBaseDir()

	storage.SaveItem(core.MediaItem{ID: "tt39123061", Type: core.MediaTypeTV, Title: "Example Series A"})
	require.NoError(t, app.SaveWatchOrderRecord(baseDir, watchorder.WatchOrderRecord{
		AniListID:   186497,
		WatchlistID: "tt39123061",
		Title:       "Example Series A",
		Items: []watchorder.WatchOrderStoredEntry{
			watchorder.EntryFromNode(watchorder.WatchOrderNode{ID: 186497, TitleEnglish: "Example Series A",
				Format: anilist.MediaFormatTv, Status: anilist.MediaStatusFinished, StartDate: "2026-04-02"},
				watchorder.WatchOrderSectionMain, 0, false, "tt39123061"),
			watchorder.EntryFromNode(watchorder.WatchOrderNode{ID: 213805, TitleEnglish: "Example Series A Season 2",
				Format: anilist.MediaFormatTv, Status: anilist.MediaStatusReleasing, StartDate: "2026-10-01"},
				watchorder.WatchOrderSectionMain, 0, false, ""),
		},
	}))

	airedAt := time.Now().Add(-48 * time.Hour).Unix()
	server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, _ *http.Request) {
		w.Header().Set("Content-Type", "application/json")
		_, _ = fmt.Fprintf(w, `{"data":{"Media":{"id":213805,"format":"TV","status":"RELEASING",
			"title":{"romaji":"Example Series A Original Season 2","english":"Example Series A Season 2"},
			"airingSchedule":{"nodes":[{"airingAt":%d,"episode":6}]}}}}`, airedAt)
	}))
	t.Cleanup(server.Close)

	client := watchorder.NewAniListClient(server.URL, watchorder.NewAniListHTTPClient(time.Millisecond, 1))
	updated, err := watchorder.CheckLatestSeasonEpisodes(context.Background(), baseDir, client, storage.GetItem("tt39123061"))
	require.NoError(t, err)
	require.True(t, updated)
	airedDate := time.Unix(airedAt, 0).UTC().Format(time.DateOnly)

	stored := storage.GetItem("tt39123061")
	require.NotNil(t, stored.LastAirDate)
	require.Equal(t, airedDate, *stored.LastAirDate)
	require.Equal(t, string(core.MediaStatusAiring), lo.FromPtr(stored.Status))

	// A restart is a dropped cache: the state is rebuilt from the journal plus the
	// sidecar, which is exactly where the airing state used to disappear.
	store.InvalidateCache()
	reloaded := storage.GetItem("tt39123061")
	require.NotNil(t, reloaded)
	require.NotNil(t, reloaded.LastAirDate, "a reload must not drop the last air date")
	require.Equal(t, airedDate, *reloaded.LastAirDate)
	require.Equal(t, string(core.MediaStatusAiring), lo.FromPtr(reloaded.Status), "a reload must not drop the airing status")
}

func TestCheckLatestSeasonEpisodesRecordsTheNewestAiredEpisode(t *testing.T) {
	setupEventStoreTest(t)
	baseDir := core.GetBaseDir()

	storage.SaveItem(core.MediaItem{
		ID:     "tt39123061",
		Type:   core.MediaTypeTV,
		Title:  "Example Series A",
		Status: ptr(string(core.MediaStatusRunning)),
	})
	require.NoError(t, app.SaveWatchOrderRecord(baseDir, watchorder.WatchOrderRecord{
		AniListID:   186497,
		WatchlistID: "tt39123061",
		Title:       "Example Series A",
		Items: []watchorder.WatchOrderStoredEntry{
			watchorder.EntryFromNode(watchorder.WatchOrderNode{ID: 186497, TitleEnglish: "Example Series A",
				Format: anilist.MediaFormatTv, Status: anilist.MediaStatusFinished, StartDate: "2026-04-02"},
				watchorder.WatchOrderSectionMain, 0, false, "tt39123061"),
			watchorder.EntryFromNode(watchorder.WatchOrderNode{ID: 213805, TitleEnglish: "Example Series A Season 2",
				Format: anilist.MediaFormatTv, Status: anilist.MediaStatusReleasing, StartDate: "2026-10-01"},
				watchorder.WatchOrderSectionMain, 0, false, ""),
		},
	}))

	airedAt := time.Now().Add(-48 * time.Hour).Unix()
	nextAt := time.Now().Add(5 * 24 * time.Hour).Unix()
	var mu sync.Mutex
	var bodies []string
	server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		body, _ := io.ReadAll(r.Body)
		mu.Lock()
		bodies = append(bodies, string(body))
		mu.Unlock()
		w.Header().Set("Content-Type", "application/json")
		_, _ = fmt.Fprintf(w, `{"data":{"Media":{"id":213805,"idMal":64534,
			"siteUrl":"https://anilist.co/anime/213805","status":"RELEASING","format":"TV","episodes":null,
			"title":{"romaji":"Example Series A Original Season 2","english":"Example Series A Season 2"},
			"nextAiringEpisode":{"airingAt":%d,"timeUntilAiring":100,"episode":7},
			"airingSchedule":{"pageInfo":{"total":7},"nodes":[
				{"airingAt":%d,"timeUntilAiring":0,"episode":6},
				{"airingAt":%d,"timeUntilAiring":100,"episode":7}
			]}}}}`, nextAt, airedAt, nextAt)
	}))
	t.Cleanup(server.Close)

	client := watchorder.NewAniListClient(server.URL, watchorder.NewAniListHTTPClient(time.Millisecond, 1))
	updated, err := watchorder.CheckLatestSeasonEpisodes(context.Background(), baseDir, client, storage.GetItem("tt39123061"))
	require.NoError(t, err)
	require.True(t, updated)

	// It asked about the airing season, not the finished first one.
	mu.Lock()
	require.Len(t, bodies, 1)
	require.Contains(t, bodies[0], "213805")
	mu.Unlock()

	stored := storage.GetItem("tt39123061")
	require.NotNil(t, stored.LastAirDate)
	require.Equal(t, time.Unix(airedAt, 0).UTC().Format(time.DateOnly), *stored.LastAirDate)
	// The second season is on the air, so the item says so: TVMaze's "Running"
	// covers a franchise between seasons just as well.
	require.NotNil(t, stored.Status)
	require.Equal(t, "Airing", *stored.Status)

	// The 3-day throttle keeps the next pass off AniList.
	updated, err = watchorder.CheckLatestSeasonEpisodes(context.Background(), baseDir, client, storage.GetItem("tt39123061"))
	require.NoError(t, err)
	require.False(t, updated)
	mu.Lock()
	require.Len(t, bodies, 1)
	mu.Unlock()

	// A title with nothing airing never asks AniList for episodes.
	require.NoError(t, app.SaveWatchOrderRecord(baseDir, watchorder.WatchOrderRecord{
		AniListID:   186497,
		WatchlistID: "tt39123061",
		Title:       "Example Series A",
		Items: []watchorder.WatchOrderStoredEntry{
			watchorder.EntryFromNode(watchorder.WatchOrderNode{ID: 186497, TitleEnglish: "Example Series A",
				Format: anilist.MediaFormatTv, Status: anilist.MediaStatusFinished, StartDate: "2026-04-02"},
				watchorder.WatchOrderSectionMain, 0, false, "tt39123061"),
		},
	}))
	updated, err = watchorder.CheckLatestSeasonEpisodes(context.Background(), baseDir, client, storage.GetItem("tt39123061"))
	require.NoError(t, err)
	// Nothing airs any more, so the item stops claiming it does; AniList is not
	// asked about episodes it does not have.
	require.True(t, updated)
	require.Equal(t, string(core.MediaStatusRunning), *storage.GetItem("tt39123061").Status)
	mu.Lock()
	require.Len(t, bodies, 1)
	mu.Unlock()
}

// The schedule call can outlive a status edit the user made meanwhile. The pass
// changed only the air date, so it must not write the status it read first.
func TestCheckLatestSeasonEpisodesKeepsStatusWrittenDuringTheRequest(t *testing.T) {
	setupEventStoreTest(t)
	baseDir := core.GetBaseDir()

	storage.SaveItem(core.MediaItem{
		ID:     "tt39123062",
		Type:   core.MediaTypeTV,
		Title:  "Example Series A",
		Status: ptr(string(core.MediaStatusAiring)),
	})
	require.NoError(t, app.SaveWatchOrderRecord(baseDir, watchorder.WatchOrderRecord{
		AniListID:   213805,
		WatchlistID: "tt39123062",
		Title:       "Example Series A",
		Items: []watchorder.WatchOrderStoredEntry{
			watchorder.EntryFromNode(watchorder.WatchOrderNode{ID: 213805, TitleEnglish: "Example Series A Season 2",
				Format: anilist.MediaFormatTv, Status: anilist.MediaStatusReleasing, StartDate: "2026-10-01"},
				watchorder.WatchOrderSectionMain, 0, false, "tt39123062"),
		},
	}))

	airedAt := time.Now().Add(-48 * time.Hour).Unix()
	var once sync.Once
	server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, _ *http.Request) {
		once.Do(func() {
			// The user marks the show ended while AniList is answering.
			require.NoError(t, storage.UpdateItemWatchOrderState("tt39123062", func(item *core.MediaItem) {
				item.Status = statusPtr(core.MediaStatusEnded)
			}))
		})
		w.Header().Set("Content-Type", "application/json")
		_, _ = fmt.Fprintf(w, `{"data":{"Media":{"id":213805,"format":"TV","status":"RELEASING",
			"title":{"romaji":"Example Series A Original Season 2","english":"Example Series A Season 2"},
			"airingSchedule":{"pageInfo":{"total":1},"nodes":[{"airingAt":%d,"timeSince":0,"episode":6}]}}}}`, airedAt)
	}))
	t.Cleanup(server.Close)

	client := watchorder.NewAniListClient(server.URL, watchorder.NewAniListHTTPClient(time.Millisecond, 1))
	updated, err := watchorder.CheckLatestSeasonEpisodes(context.Background(), baseDir, client, storage.GetItem("tt39123062"))
	require.NoError(t, err)
	require.True(t, updated)

	stored := storage.GetItem("tt39123062")
	require.NotNil(t, stored)
	require.Equal(t, string(core.MediaStatusEnded), lo.FromPtr(stored.Status),
		"the pass did not change the status, so the user's edit must stand")
	require.Equal(t, time.Unix(airedAt, 0).UTC().Format(time.DateOnly), lo.FromPtr(stored.LastAirDate),
		"the air date the pass did find is still written")
}
