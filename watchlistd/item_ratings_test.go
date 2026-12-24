package watchlist

import (
	"fmt"
	"net/http"
	"os"
	"path/filepath"
	"testing"

	"github.com/actions-bot-builder/dotfiles/watchlistd/anilist"
	app "github.com/actions-bot-builder/dotfiles/watchlistd/app"
	catalogue "github.com/actions-bot-builder/dotfiles/watchlistd/catalogue"
	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	"github.com/actions-bot-builder/dotfiles/watchlistd/internal/config"
	storage "github.com/actions-bot-builder/dotfiles/watchlistd/storage"
	watchorder "github.com/actions-bot-builder/dotfiles/watchlistd/watchorder"
	"github.com/stretchr/testify/require"
)

// stubIMDbGraphQL points the shared HTTP client at canned IMDb summaries. The
// item ratings pass and the direct lookup tests share one transport, just as
// production shares one client.
func stubIMDbGraphQL(t *testing.T, handler func(*http.Request) *http.Response) {
	t.Helper()
	stubHTTPClient(t, handler)
}

func imdbGraphQLRating(rating float64, votes int64) string {
	return fmt.Sprintf(`{"data":{"title":{"ratingsSummary":{"aggregateRating":%g,"voteCount":%d}}}}`,
		rating, votes)
}

const syntheticRatingAiringID uint64 = 900102

func itemRatingsAnimeFixture() (core.MediaItem, map[string]watchorder.WatchOrderRecord) {
	tags := []string{core.AnimeTag}
	item := core.MediaItem{
		ID: "tt9000001", Type: core.MediaTypeTV, Title: "Example Series A",
		Tags: &tags, Progress: new(uint32(1)), TotalUnits: new(uint32(3)),
	}
	season := func(id uint64, number int, status anilist.MediaStatus, startDate string) watchorder.WatchOrderStoredEntry {
		title := fmt.Sprintf("Example Series A Season %d", number)
		return watchorder.WatchOrderStoredEntry{
			ID: watchorder.FlexUint64(id), TitleEnglish: title, TitleRomaji: title,
			Format: anilist.MediaFormatTv, Status: status,
			StartDate: startDate, Section: watchorder.WatchOrderSectionMain,
		}
	}
	record := watchorder.WatchOrderRecord{
		AniListID: 900101, WatchlistID: item.ID, Title: item.Title,
		Items: []watchorder.WatchOrderStoredEntry{
			season(900101, 1, anilist.MediaStatusFinished, "2020-01-01"),
			season(syntheticRatingAiringID, 2, anilist.MediaStatusReleasing, "2026-01-01"),
		},
	}
	return item, map[string]watchorder.WatchOrderRecord{watchorder.RecordKey(record): record}
}

// Scores cached while item ratings came from OMDb can predate the live IMDb
// summary by weeks. The version bump is what makes the fix visible on the
// first scheduled pass instead of after the old record expires.
func TestItemRatingsCacheDiscardsOMDbEraScores(t *testing.T) {
	path := filepath.Join(t.TempDir(), catalogue.ItemRatingsFileName)
	stale := `{"version":1,"entries":{"tt45368240":{` +
		`"imdb_rating":7.9,"imdb_votes":165,"fetched_at":"2026-12-09T00:00:00Z"}}}`
	require.NoError(t, os.WriteFile(path, []byte(stale), 0o644))

	cache := catalogue.NewItemRatingsCacheAt(path)
	_, cached := cache.Peek("tt45368240")

	require.False(t, cached, "an OMDb-era score must not survive the live IMDb switch")
}

// stubSharedAniListHTTP removes the production pacing from the client the
// scheduled pass constructs.
func stubSharedAniListHTTP(t *testing.T) {
	t.Helper()
	watchorder.AnilistSharedMu.Lock()
	previous := watchorder.AnilistSharedClient
	watchorder.AnilistSharedClient = watchorder.NewAniListHTTPClient(0, 0)
	watchorder.AnilistSharedMu.Unlock()
	t.Cleanup(func() {
		watchorder.AnilistSharedMu.Lock()
		watchorder.AnilistSharedClient = previous
		watchorder.AnilistSharedMu.Unlock()
	})
}

func rampartsAniListStub(t *testing.T, calls *int) func(string, uint64, string) (int, string) {
	return func(op string, id uint64, _ string) (int, string) {
		require.Equal(t, "AnimeRating", op)
		require.Equal(t, syntheticRatingAiringID, id)
		*calls++
		return 0, `{"data":{"Media":{"id":900102,"status":"RELEASING","averageScore":82,` +
			`"stats":{"scoreDistribution":[{"score":100,"amount":3000},` +
			`{"score":90,"amount":1000}]}}}}`
	}
}

// Example Series A fixture: one watchlist row owns the franchise, whose
// latest season (synthetic AniList ID 900102) is still airing.
func TestRefreshItemRatingsCachesBothProvidersForAnAnime(t *testing.T) {
	_, _, _ = setupTestApp(t)
	ratings := newTestItemRatingsCache(t)
	anime, orders := itemRatingsAnimeFixture()
	storage.SaveItem(anime)
	require.NoError(t, watchorder.ReplaceWatchOrders(core.GetBaseDir(), orders))
	stubSharedAniListHTTP(t)

	imdbCalls := 0
	stubIMDbGraphQL(t, func(*http.Request) *http.Response {
		imdbCalls++
		return jsonResponse(http.StatusOK, imdbGraphQLRating(6.9, 6000))
	})
	anilistCalls := 0
	stubDefaultAniListEndpoint(t, rampartsAniListStub(t, &anilistCalls))

	require.Equal(t, 1, ratings.RefreshAll(t.Context()))

	record, ok := ratings.Peek(anime.ID)
	require.True(t, ok)
	require.NotNil(t, record.ImdbRating)
	require.InDelta(t, 6.9, *record.ImdbRating, 0.001)
	require.NotNil(t, record.ImdbVotes)
	require.Equal(t, int64(6000), *record.ImdbVotes)
	require.NotNil(t, record.AnilistRating)
	require.InDelta(t, 8.2, *record.AnilistRating, 0.001)
	require.NotNil(t, record.AnilistVotes)
	require.Equal(t, int64(4000), *record.AnilistVotes, "votes are the summed score histogram")
	require.NotNil(t, record.AnilistID)
	require.Equal(t, int64(syntheticRatingAiringID), *record.AnilistID)
	require.NotNil(t, record.AnilistSeason)
	require.Equal(t, int64(2), *record.AnilistSeason, "season comes from the watch order, not progress")

	// The item query carries the scores, and the stored item stays untouched:
	// ratings are response-only derived data, never journaled.
	item := (&app.WatchlistServer{ItemRatings: ratings}).ApiItems(storage.LoadItems())[0]
	require.NotNil(t, item.ImdbRating)
	require.InDelta(t, 6.9, *item.ImdbRating, 0.001)
	require.NotNil(t, item.AnilistRating)
	require.InDelta(t, 8.2, *item.AnilistRating, 0.001)
	require.NotNil(t, item.AnilistSeason)
	require.Equal(t, int64(2), *item.AnilistSeason)
	require.Nil(t, storage.GetItem(anime.ID).ImdbRating)
	require.Nil(t, storage.GetItem(anime.ID).AnilistRating)

	// A fresh entry is not fetched again on the next scheduled pass.
	require.Equal(t, 0, ratings.RefreshAll(t.Context()))
	require.Equal(t, 1, imdbCalls)
	require.Equal(t, 1, anilistCalls)
}

func TestDaemonItemRatingsCachesStayWithTheirOwner(t *testing.T) {
	_, _, _ = setupTestApp(t)
	item := core.MediaItem{ID: "tt7812345", Type: core.MediaTypeMovie, Title: "Cache Ownership"}
	storage.SaveItem(item)
	stubIMDbGraphQL(t, func(*http.Request) *http.Response {
		return jsonResponse(http.StatusOK, imdbGraphQLRating(7.3, 1200))
	})

	daemonA := app.NewDaemon(&config.Settings{})
	daemonA.ItemRatings = catalogue.NewItemRatingsCacheAt(filepath.Join(t.TempDir(), catalogue.ItemRatingsFileName))
	daemonB := app.NewDaemon(&config.Settings{})
	daemonB.ItemRatings = catalogue.NewItemRatingsCacheAt(filepath.Join(t.TempDir(), catalogue.ItemRatingsFileName))

	_, apiA, err := app.NewWatchlistRouterWithLAN(t.Context(), &config.Settings{}, nil, daemonA.ItemRatings)
	require.NoError(t, err)
	require.Same(t, daemonA.ItemRatings, apiA.ItemRatings)
	_, apiB, err := app.NewWatchlistRouterWithLAN(t.Context(), &config.Settings{}, nil, daemonB.ItemRatings)
	require.NoError(t, err)
	require.Same(t, daemonB.ItemRatings, apiB.ItemRatings)

	require.Equal(t, 1, daemonA.ItemRatings.RefreshAll(t.Context()))
	responseA := apiA.ApiItems([]core.MediaItem{item})[0]
	require.NotNil(t, responseA.ImdbRating)
	require.InDelta(t, 7.3, *responseA.ImdbRating, 0.001)

	cacheA, err := os.ReadFile(daemonA.ItemRatings.Path)
	require.NoError(t, err)
	responseB := apiB.ApiItems([]core.MediaItem{item})[0]
	require.Nil(t, responseB.ImdbRating)
	require.NoFileExists(t, daemonB.ItemRatings.Path)
	cacheAAfter, err := os.ReadFile(daemonA.ItemRatings.Path)
	require.NoError(t, err)
	require.Equal(t, cacheA, cacheAAfter)
}

func TestDaemonItemRatingsCacheUsesStorageSetAfterConstruction(t *testing.T) {
	daemon := app.NewDaemon(&config.Settings{})
	baseDir := t.TempDir()
	useTestStorage(t, baseDir)

	require.Equal(t, filepath.Join(baseDir, catalogue.ItemRatingsFileName), daemon.RatingsCache().Path)
}

func TestServerWithoutItemRatingsCacheStillSerializesItems(t *testing.T) {
	_, _, _ = setupTestApp(t)
	item := core.MediaItem{ID: "tt7812345", Type: core.MediaTypeMovie, Title: "No ratings cache"}

	got := (&app.WatchlistServer{}).ApiItems([]core.MediaItem{item})

	require.Len(t, got, 1)
	require.Equal(t, item.Title, got[0].Title)
}

// A regular series is IMDb-only and must not spend an AniList request.
func TestRefreshItemRatingsSkipsAniListForANonAnimeSeries(t *testing.T) {
	_, _, _ = setupTestApp(t)
	ratings := newTestItemRatingsCache(t)
	storage.SaveItem(core.MediaItem{ID: "tt_regular", Type: core.MediaTypeTV, Title: "A Regular Show"})
	stubSharedAniListHTTP(t)
	stubIMDbGraphQL(t, func(*http.Request) *http.Response {
		return jsonResponse(http.StatusOK, imdbGraphQLRating(7.8, 21318))
	})
	anilistCalls := 0
	stubDefaultAniListEndpoint(t, func(string, uint64, string) (int, string) {
		anilistCalls++
		return 0, `{"data":{"Media":{"id":1,"status":"FINISHED","averageScore":80}}}`
	})

	require.Equal(t, 1, ratings.RefreshAll(t.Context()))
	record, ok := ratings.Peek("tt_regular")
	require.True(t, ok)
	require.NotNil(t, record.ImdbRating)
	require.InDelta(t, 7.8, *record.ImdbRating, 0.001)
	require.Nil(t, record.AnilistRating)
	require.Nil(t, record.AnilistID)
	require.Zero(t, anilistCalls)
}

// An AniList outage keeps the IMDb score: the providers are independent.
func TestRefreshItemRatingsKeepsImdbWhenAniListFails(t *testing.T) {
	_, _, _ = setupTestApp(t)
	ratings := newTestItemRatingsCache(t)
	anime, orders := itemRatingsAnimeFixture()
	storage.SaveItem(anime)
	require.NoError(t, watchorder.ReplaceWatchOrders(core.GetBaseDir(), orders))
	stubSharedAniListHTTP(t)
	stubIMDbGraphQL(t, func(*http.Request) *http.Response {
		return jsonResponse(http.StatusOK, imdbGraphQLRating(6.9, 6000))
	})
	stubDefaultAniListEndpoint(t, func(string, uint64, string) (int, string) {
		return http.StatusInternalServerError, `{"errors":[{"message":"boom"}]}`
	})

	require.Equal(t, 1, ratings.RefreshAll(t.Context()))
	record, ok := ratings.Peek(anime.ID)
	require.True(t, ok)
	require.NotNil(t, record.ImdbRating)
	require.InDelta(t, 6.9, *record.ImdbRating, 0.001)
	require.Nil(t, record.AnilistRating, "a failed provider answers with no field, not a zero")
}

// A provider that says it knows no such title is an answer: the item is not
// asked again on the next cycle, so a missing title cannot hammer IMDb.
func TestRefreshItemRatingsCachesATitleIMDbDoesNotKnow(t *testing.T) {
	_, _, _ = setupTestApp(t)
	ratings := newTestItemRatingsCache(t)
	storage.SaveItem(core.MediaItem{ID: "tt_unknown", Type: core.MediaTypeTV, Title: "An Unknown Show"})
	imdbCalls := 0
	stubIMDbGraphQL(t, func(*http.Request) *http.Response {
		imdbCalls++
		return jsonResponse(http.StatusOK, `{"data":{"title":null}}`)
	})

	require.Equal(t, 1, ratings.RefreshAll(t.Context()))
	record, ok := ratings.Peek("tt_unknown")
	require.True(t, ok, "a definitive miss is cached")
	require.Nil(t, record.ImdbRating)
	require.Equal(t, 0, ratings.RefreshAll(t.Context()))
	require.Equal(t, 1, imdbCalls)
}

// A failed IMDb request is not an answer: the cache stays empty so the next
// pass retries instead of hiding the score for a week.
func TestRefreshItemRatingsRetriesAfterAnIMDbFailure(t *testing.T) {
	_, _, _ = setupTestApp(t)
	ratings := newTestItemRatingsCache(t)
	storage.SaveItem(core.MediaItem{ID: "tt4000080", Type: core.MediaTypeMovie, Title: "A Retried Movie"})
	imdbCalls := 0
	stubIMDbGraphQL(t, func(*http.Request) *http.Response {
		imdbCalls++
		if imdbCalls == 1 {
			return jsonResponse(http.StatusInternalServerError, `{"errors":[{"message":"busy"}]}`)
		}
		return jsonResponse(http.StatusOK, imdbGraphQLRating(8.7, 83471))
	})

	require.Zero(t, ratings.RefreshAll(t.Context()),
		"a failed provider call did not refresh a cache entry")
	_, cached := ratings.Peek("tt4000080")
	require.False(t, cached, "a provider failure must not be stored as a miss")

	require.Equal(t, 1, ratings.RefreshAll(t.Context()))
	record, ok := ratings.Peek("tt4000080")
	require.True(t, ok)
	require.NotNil(t, record.ImdbRating)
	require.InDelta(t, 8.7, *record.ImdbRating, 0.001)
	require.Equal(t, 2, imdbCalls)
}

// The reported regression: OMDb still served the first 165 votes as 7.9 while
// IMDb's live summary had 8.7 from 83k votes. The live summary must win, and
// OMDb must not be asked for an item rating at all.
func TestRefreshItemRatingsTakesTheLiveIMDbScoreNotTheStaleOMDbOne(t *testing.T) {
	_, _, _ = setupTestApp(t)
	ratings := newTestItemRatingsCache(t)
	storage.SaveItem(core.MediaItem{ID: "tt45368240", Type: core.MediaTypeMovie, Title: "You Can See Everything"})
	omdbCalls := 0
	stubOMDb(t, func(*http.Request) *http.Response {
		omdbCalls++
		return jsonResponse(http.StatusOK,
			`{"Response":"true","imdbRating":"7.9","imdbVotes":"165"}`)
	})
	imdbCalls := 0
	stubIMDbGraphQL(t, func(request *http.Request) *http.Response {
		imdbCalls++
		require.Contains(t, request.URL.Query().Get("query"), "tt45368240")
		return jsonResponse(http.StatusOK, imdbGraphQLRating(8.7, 83471))
	})

	require.Equal(t, 1, ratings.RefreshAll(t.Context()))
	record, ok := ratings.Peek("tt45368240")
	require.True(t, ok)
	require.NotNil(t, record.ImdbRating)
	require.InDelta(t, 8.7, *record.ImdbRating, 0.001)
	require.NotNil(t, record.ImdbVotes)
	require.Equal(t, int64(83471), *record.ImdbVotes)
	require.Equal(t, 1, imdbCalls)
	require.Zero(t, omdbCalls, "a stale OMDb score must never stand in for IMDb's live rating")
}

// An item no provider can look up (no IMDb id, no AniList target) records the
// miss once instead of being rescanned on every scheduled pass.
func TestRefreshItemRatingsCachesAnItemNoProviderCanAnswer(t *testing.T) {
	_, _, _ = setupTestApp(t)
	ratings := newTestItemRatingsCache(t)
	storage.SaveItem(core.MediaItem{ID: "custom-1", Type: core.MediaTypeTV, Title: "A Local Show"})
	imdbCalls := 0
	stubIMDbGraphQL(t, func(*http.Request) *http.Response {
		imdbCalls++
		return jsonResponse(http.StatusOK, `{"data":{"title":null}}`)
	})

	require.Equal(t, 1, ratings.RefreshAll(t.Context()))
	require.Equal(t, 0, ratings.RefreshAll(t.Context()))
	require.Zero(t, imdbCalls, "a non-IMDb id never reaches IMDb")
}

// An AniList-tracked anime without a watch order has a media id but no season
// the daemon can vouch for; the client renders the missing season as S?.
func TestRefreshItemRatingsLeavesTheSeasonUnknownWithoutAWatchOrder(t *testing.T) {
	_, _, _ = setupTestApp(t)
	ratings := newTestItemRatingsCache(t)
	animeTags := []string{core.AnimeTag}
	storage.SaveItem(core.MediaItem{
		ID:    "al:anime:12345",
		Type:  core.MediaTypeTV,
		Title: "An Anime",
		Tags:  &animeTags,
	})
	stubSharedAniListHTTP(t)
	anilistCalls := 0
	stubDefaultAniListEndpoint(t, func(_ string, id uint64, _ string) (int, string) {
		anilistCalls++
		require.Equal(t, uint64(12345), id)
		return 0, `{"data":{"Media":{"id":12345,"status":"FINISHED","averageScore":74,` +
			`"stats":{"scoreDistribution":[{"score":80,"amount":1200}]}}}}`
	})

	require.Equal(t, 1, ratings.RefreshAll(t.Context()))
	record, ok := ratings.Peek("al:anime:12345")
	require.True(t, ok)
	require.NotNil(t, record.AnilistRating)
	require.InDelta(t, 7.4, *record.AnilistRating, 0.001)
	require.NotNil(t, record.AnilistID)
	require.Equal(t, int64(12345), *record.AnilistID)
	require.Nil(t, record.AnilistSeason)
	require.Equal(t, 1, anilistCalls)
}

// A season tracked as its own watchlist row takes that row's entry, so its
// score and suffix never come from a different season of the franchise.
func TestRefreshItemRatingsScoresTheSeasonItsRowStandsFor(t *testing.T) {
	_, _, _ = setupTestApp(t)
	ratings := newTestItemRatingsCache(t)
	anime, orders := itemRatingsAnimeFixture()
	storage.SaveItem(anime)
	seasonTags := []string{core.AnimeTag}
	seasonTwo := core.MediaItem{ID: "test:series-ratings-season-2", Type: core.MediaTypeTV,
		Title: "Example Series A Season 2", Tags: &seasonTags}
	storage.SaveItem(seasonTwo)

	record := orders[anime.ID]
	for index := range record.Items {
		if uint64(record.Items[index].ID) == syntheticRatingAiringID {
			record.Items[index].LinkedWatchlistID = seasonTwo.ID
		}
	}
	require.NoError(t, watchorder.ReplaceWatchOrders(core.GetBaseDir(), orders))
	stubSharedAniListHTTP(t)
	stubIMDbGraphQL(t, func(*http.Request) *http.Response {
		return jsonResponse(http.StatusOK, `{"data":{"title":null}}`)
	})
	stubDefaultAniListEndpoint(t, func(_ string, id uint64, _ string) (int, string) {
		return 0, fmt.Sprintf(`{"data":{"Media":{"id":%d,"status":"RELEASING","averageScore":82,`, id) +
			`"stats":{"scoreDistribution":[{"score":100,"amount":4000}]}}}}`
	})

	require.Equal(t, 2, ratings.RefreshAll(t.Context()))
	seasonRecord, ok := ratings.Peek(seasonTwo.ID)
	require.True(t, ok)
	require.NotNil(t, seasonRecord.AnilistID)
	require.Equal(t, int64(syntheticRatingAiringID), *seasonRecord.AnilistID)
	require.NotNil(t, seasonRecord.AnilistSeason)
	require.Equal(t, int64(2), *seasonRecord.AnilistSeason)
}
