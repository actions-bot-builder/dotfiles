package watchlist

import (
	"context"
	"encoding/json"
	"fmt"
	"net/http"
	"strings"
	"sync"
	"testing"
	"time"

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	seriesgraph "github.com/actions-bot-builder/dotfiles/watchlistd/seriesgraph"
	watchorder "github.com/actions-bot-builder/dotfiles/watchlistd/watchorder"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
	"github.com/stretchr/testify/require"
)

func stubSeriesGraph(t *testing.T, handler func(*http.Request) *http.Response) *seriesgraph.SeriesGraphClient {
	t.Helper()
	client := seriesgraph.NewSeriesGraphClient()
	client.ApiURL = "https://seriesgraph.test/api"
	// Tests must not wait out the production retry pacing.
	client.BaseDelay = 0
	stubHTTPClient(t, handler)
	return client
}

const seriesGraphExampleSearch = `{"results":[
  {"id":800001,"name":"Example Series A","original_name":"Example Series A","popularity":47.6,"first_air_date":"2004-04-07","overview":"Example anime plot."},
  {"id":800002,"name":"Example Series A: New Season","original_name":"Example Series A: New Season","popularity":18.8,"first_air_date":"2025-10-03","overview":"Example series plot."}
]}`

func TestSeriesGraphSearchRetriesTransientFailures(t *testing.T) {
	attempts := 0
	client := stubSeriesGraph(t, func(*http.Request) *http.Response {
		attempts++
		if attempts == 1 {
			return jsonResponse(http.StatusBadGateway, "")
		}
		return jsonResponse(http.StatusOK, seriesGraphExampleSearch)
	})

	results, err := client.SearchShows(context.Background(), "Example Series A")
	require.NoError(t, err)
	require.Equal(t, 2, attempts)
	require.Len(t, results, 2)
	require.Equal(t, int64(800001), results[0].Id)
	require.Equal(t, "Example Series A", *results[0].OriginalName)
	require.InDelta(t, 47.6, float64(*results[0].Popularity), 0.01)
}

func TestSeriesGraphSearchRejectsAClientErrorWithoutRetry(t *testing.T) {
	attempts := 0
	client := stubSeriesGraph(t, func(*http.Request) *http.Response {
		attempts++
		return jsonResponse(http.StatusNotFound, "")
	})

	_, err := client.SearchShows(context.Background(), "Example Series A")
	require.Error(t, err)
	require.Equal(t, 1, attempts)
}

func TestSeriesGraphSearchBuildsProviderURLAndPoster(t *testing.T) {
	var gotPath, gotTerm string
	client := stubSeriesGraph(t, func(request *http.Request) *http.Response {
		gotPath = request.URL.Path
		gotTerm = request.URL.Query().Get("searchTerm")
		return jsonResponse(http.StatusOK,
			`{"results":[{"id":42,"name":"Tagged Show","poster_path":"/abc.jpg"}]}`)
	})

	results, err := client.SearchShows(context.Background(), "  Tagged Show [2024]  ")
	require.NoError(t, err)
	require.Equal(t, "/api/shows/search", gotPath)
	require.Equal(t, "Tagged Show", gotTerm)
	require.Len(t, results, 1)
	require.Equal(t, "https://image.tmdb.org/t/p/w185/abc.jpg", *results[0].PosterUrl)
}

func TestSeriesGraphSearchCachesResultsIncludingEmpty(t *testing.T) {
	calls := map[string]int{}
	client := stubSeriesGraph(t, func(request *http.Request) *http.Response {
		term := request.URL.Query().Get("searchTerm")
		calls[term]++
		if term == "Missing Show" {
			return jsonResponse(http.StatusOK, `{"results":[]}`)
		}
		return jsonResponse(http.StatusOK, seriesGraphExampleSearch)
	})

	first, err := client.SearchShows(context.Background(), "  Example Series A [2024]  ")
	require.NoError(t, err)
	require.Len(t, first, 2)
	first[0].Name = "Mutated"
	*first[0].OriginalName = "Mutated"

	second, err := client.SearchShows(context.Background(), "example series a")
	require.NoError(t, err)
	require.Len(t, second, 2)
	require.Equal(t, "Example Series A", second[0].Name, "cached results must not share slices with callers")
	require.Equal(t, "Example Series A", *second[0].OriginalName)
	require.Equal(t, 1, calls["Example Series A"])

	emptyFirst, err := client.SearchShows(context.Background(), "Missing Show")
	require.NoError(t, err)
	require.Empty(t, emptyFirst)
	emptySecond, err := client.SearchShows(context.Background(), "  missing show [2024]")
	require.NoError(t, err)
	require.Empty(t, emptySecond)
	require.Equal(t, 1, calls["Missing Show"], "an empty search result is cached too")
}

func TestSeriesGraphResolveReusesCachedSearch(t *testing.T) {
	searches := 0
	client := stubSeriesGraph(t, func(request *http.Request) *http.Response {
		switch request.URL.Path {
		case "/api/shows/search":
			searches++
			return jsonResponse(http.StatusOK,
				`{"results":[{"id":800001,"name":"Example Series A","popularity":9.5}]}`)
		}
		return jsonResponse(http.StatusNotFound, "")
	})

	for i := 0; i < 2; i++ {
		show, err := client.Resolve(context.Background(), "Example Series A", "", 0)
		require.NoError(t, err)
		require.Equal(t, int64(800001), show.Id)
	}
	require.Equal(t, 1, searches)
}

func TestSeriesGraphResolveUsesImdbIdToDisambiguate(t *testing.T) {
	client := stubSeriesGraph(t, func(request *http.Request) *http.Response {
		switch request.URL.Path {
		case "/api/shows/search":
			return jsonResponse(http.StatusOK, seriesGraphExampleSearch)
		case "/api/shows/800001":
			return jsonResponse(http.StatusOK,
				`{"id":800001,"name":"Example Series A","first_air_date":"2004-04-07","external_ids":{"imdb_id":"tt0000001"}}`)
		case "/api/shows/800002":
			return jsonResponse(http.StatusOK,
				`{"id":800002,"name":"Example Series A: New Season","first_air_date":"2025-10-03","external_ids":{"imdb_id":"tt7000007"}}`)
		}
		return jsonResponse(http.StatusNotFound, "")
	})

	show, err := client.Resolve(context.Background(), "Example Series A", "tt7000007", 0)
	require.NoError(t, err)
	require.Equal(t, int64(800002), show.Id)
	require.Equal(t, "Example Series A: New Season", show.Name)
	require.Equal(t, "2025", *show.Year)
	require.True(t, *show.ImdbMatched)
	require.Equal(t, "tt7000007", *show.ExpectedImdbId)
}

func TestSeriesGraphResolveFallsBackToMostPopularTitleMatch(t *testing.T) {
	client := stubSeriesGraph(t, func(request *http.Request) *http.Response {
		switch request.URL.Path {
		case "/api/shows/search":
			return jsonResponse(http.StatusOK, seriesGraphExampleSearch)
		case "/api/shows/800001":
			return jsonResponse(http.StatusOK,
				`{"id":800001,"name":"Example Series A","first_air_date":"2004-04-07","overview":"Example anime plot.","external_ids":{"imdb_id":"tt0000001"}}`)
		case "/api/shows/800002":
			return jsonResponse(http.StatusOK,
				`{"id":800002,"name":"Example Series A: New Season","first_air_date":"2025-10-03","external_ids":{"imdb_id":"tt7000007"}}`)
		}
		return jsonResponse(http.StatusNotFound, "")
	})

	show, err := client.Resolve(context.Background(), "Example Series A", "tt9999999", 0)
	require.NoError(t, err)
	require.Equal(t, int64(800001), show.Id)
	require.False(t, *show.ImdbMatched)
	require.Equal(t, "tt9999999", *show.ExpectedImdbId)
	require.Equal(t, "Example anime plot.", *show.Synopsis)
	require.Equal(t, "2004", *show.Year)
}

func TestSeriesGraphResolvePreferredMatchShortCircuitsVerification(t *testing.T) {
	details := 0
	client := stubSeriesGraph(t, func(request *http.Request) *http.Response {
		switch {
		case request.URL.Path == "/api/shows/search":
			// 800001 is the more popular title match, but 800002 carries the id.
			return jsonResponse(http.StatusOK, `{"results":[
			  {"id":800001,"name":"Example Series A","popularity":47.6},
			  {"id":800002,"name":"Example Series A","popularity":18.8}
			]}`)
		case strings.HasPrefix(request.URL.Path, "/api/shows/"):
			details++
			return jsonResponse(http.StatusOK,
				fmt.Sprintf(`{"id":%s,"name":"Example Series A","external_ids":{"imdb_id":"tt7000007"}}`,
					strings.TrimPrefix(request.URL.Path, "/api/shows/")))
		}
		return jsonResponse(http.StatusNotFound, "")
	})

	show, err := client.Resolve(context.Background(), "Example Series A", "tt7000007", 0)
	require.NoError(t, err)
	// The most popular title match is checked first; no fallback walk needed.
	require.Equal(t, int64(800001), show.Id)
	require.Equal(t, 1, details)
	require.True(t, *show.ImdbMatched)
}

func TestSeriesGraphResolveOverrideSkipsSearchAndFlagsMismatch(t *testing.T) {
	searched := false
	client := stubSeriesGraph(t, func(request *http.Request) *http.Response {
		if request.URL.Path == "/api/shows/search" {
			searched = true
		}
		return jsonResponse(http.StatusOK,
			`{"id":999,"name":"Overridden Show","first_air_date":"2021-02-03","external_ids":{"imdb_id":"tt9990001"}}`)
	})

	show, err := client.Resolve(context.Background(), "Example Series A", "tt7000007", 999)
	require.NoError(t, err)
	require.False(t, searched)
	require.Equal(t, int64(999), show.Id)
	require.Equal(t, "Overridden Show", show.Name)
	require.Equal(t, "2021", *show.Year)
	require.False(t, *show.ImdbMatched)
	require.Equal(t, "tt7000007", *show.ExpectedImdbId)
}

func TestSeriesGraphResolveWithoutTitleMatchIsNotFound(t *testing.T) {
	client := stubSeriesGraph(t, func(*http.Request) *http.Response {
		return jsonResponse(http.StatusOK, `{"results":[{"id":1,"name":"Some Other Show"}]}`)
	})

	_, err := client.Resolve(context.Background(), "Unfindable Title", "", 0)
	require.ErrorIs(t, err, seriesgraph.ErrSeriesGraphNotFound)
}

func TestSeriesGraphSeasonRatingsSortAndDropUnratedSeasons(t *testing.T) {
	client := stubSeriesGraph(t, func(*http.Request) *http.Response {
		return jsonResponse(http.StatusOK, `[
		  {"season_number":2,"episodes":[
		    {"episode_number":2,"vote_average":7.0,"num_votes":5},
		    {"episode_number":1,"vote_average":8.0,"num_votes":9}
		  ]},
		  {"season_number":1,"episodes":[{"episode_number":1,"name":"Pilot","imdb_rating":8.4,"imdb_votes":100}]},
		  {"season_number":3,"episodes":[{"episode_number":1,"name":"Announced"}]}
		]`)
	})

	seasons, err := client.SeasonRatings(context.Background(), 7)
	require.NoError(t, err)
	require.Len(t, seasons, 2, "an unrated season must not add an empty column")
	require.Equal(t, 1, seasons[0].SeasonNumber)
	require.Equal(t, 2, seasons[1].SeasonNumber)
	require.InDelta(t, 8.4, float64(*seasons[0].Episodes[0].Rating), 0.001)
	require.Equal(t, 100, *seasons[0].Episodes[0].Votes)
	require.InDelta(t, 7.5, float64(*seasons[1].AverageRating), 0.001)
	require.Equal(t, 1, seasons[1].Episodes[0].EpisodeNumber)
	require.InDelta(t, 8.0, float64(*seasons[1].Episodes[0].Rating), 0.001)
}

func TestSeriesGraphStartSeason(t *testing.T) {
	require.Equal(t, 1, seriesgraph.SeriesGraphStartSeason(0, 3))
	require.Equal(t, 2, seriesgraph.SeriesGraphStartSeason(1, 3))
	require.Equal(t, 1, seriesgraph.SeriesGraphStartSeason(3, 3), "a finished run opens at season 1")
	require.Equal(t, 1, seriesgraph.SeriesGraphStartSeason(9, 3))
}

func TestSeriesGraphMergesUpcomingEpisodesIntoTheLastSeason(t *testing.T) {
	seasons := []watchlistapi.SeriesGraphSeason{
		{SeasonNumber: 1, Episodes: []watchlistapi.SeriesGraphEpisode{{SeasonNumber: 1, EpisodeNumber: 1}}},
		{SeasonNumber: 2, Episodes: []watchlistapi.SeriesGraphEpisode{{SeasonNumber: 2, EpisodeNumber: 1}}},
	}

	merged := seriesgraph.MergeUpcomingEpisodes(seasons, []watchorder.AniListAiringEpisode{
		{Episode: 1, AiringAt: 1794495360},
		{Episode: 3, AiringAt: 1795100160},
		{Episode: 2, AiringAt: 1795704960},
	})
	require.Len(t, merged[0].Episodes, 1)
	require.Len(t, merged[1].Episodes, 3)
	require.Equal(t, 2, merged[1].Episodes[1].EpisodeNumber)
	require.True(t, *merged[1].Episodes[1].Announced)
	require.Equal(t, time.Unix(1795704960, 0).UTC().Format(time.DateOnly),
		*merged[1].Episodes[1].AirDate)
	require.Equal(t, 3, merged[1].Episodes[2].EpisodeNumber)
	require.Equal(t, 2, merged[1].Episodes[2].SeasonNumber)
}

func TestSearchSeriesGraphShowsHandler(t *testing.T) {
	handler, _, _ := setupTestApp(t)
	stubHTTPClient(t, func(request *http.Request) *http.Response {
		require.Equal(t, "/api/shows/search", request.URL.Path)
		require.Equal(t, "Example Series A", request.URL.Query().Get("searchTerm"))
		return jsonResponse(http.StatusOK, seriesGraphExampleSearch)
	})

	recorder := do(t, handler, http.MethodGet, "/api/shows/search?q=Example%20Series%20A", nil)
	requireStatus(t, recorder, http.StatusOK)
	var results []watchlistapi.SeriesGraphSearchResult
	require.NoError(t, json.Unmarshal(recorder.Body.Bytes(), &results))
	require.Len(t, results, 2)
	require.Equal(t, int64(800002), results[1].Id)
}

// A single space passes the contract's minLength, so the handler's own trim is
// what refuses a blank query.
func TestSearchSeriesGraphShowsHandlerRejectsABlankQuery(t *testing.T) {
	handler, _, _ := setupTestApp(t)

	recorder := do(t, handler, http.MethodGet, "/api/shows/search?q=%20", nil)
	requireStatus(t, recorder, http.StatusBadGateway)
	body := decodeJSON[watchlistapi.BadGatewayJSONResponse](t, recorder)
	require.Equal(t, string(core.ApiErrorInvalidQuery), body.Code)
}

// A SeriesGraph failure keeps its own error code, and a definitive status is not
// retried, so the caller sees the provider's answer rather than a timeout.
func TestSearchSeriesGraphShowsHandlerReportsProviderFailure(t *testing.T) {
	var calls int
	handler, _, _ := setupTestApp(t)
	stubHTTPClient(t, func(*http.Request) *http.Response {
		calls++
		return jsonResponse(http.StatusNotFound, "")
	})

	recorder := do(t, handler, http.MethodGet, "/api/shows/search?q=missing", nil)
	requireStatus(t, recorder, http.StatusBadGateway)
	require.Equal(t, 1, calls, "a 404 is final; only a transient status is retried")
	body := decodeJSON[watchlistapi.BadGatewayJSONResponse](t, recorder)
	require.Equal(t, string(core.ApiErrorSeriesgraphError), body.Code)
	require.Contains(t, body.Message, "HTTP 404")
}

func TestGetSeriesGraphHandlerRejectsABlankTitle(t *testing.T) {
	handler, _, _ := setupTestApp(t)

	recorder := do(t, handler, http.MethodGet, "/api/shows/graph?title=%20", nil)
	requireStatus(t, recorder, http.StatusBadGateway)
	body := decodeJSON[watchlistapi.BadGatewayJSONResponse](t, recorder)
	require.Equal(t, string(core.ApiErrorInvalidQuery), body.Code)
}

// A SeriesGraph failure keeps its own code here too: the caller can tell a
// provider outage from a title the catalogue does not have.
func TestGetSeriesGraphHandlerReportsProviderFailure(t *testing.T) {
	handler, _, _ := setupTestApp(t)
	stubHTTPClient(t, func(*http.Request) *http.Response {
		return jsonResponse(http.StatusNotFound, "")
	})

	recorder := do(t, handler, http.MethodGet, "/api/shows/graph?title=Example%20Series%20A", nil)
	requireStatus(t, recorder, http.StatusBadGateway)
	body := decodeJSON[watchlistapi.BadGatewayJSONResponse](t, recorder)
	require.Equal(t, string(core.ApiErrorSeriesgraphError), body.Code)
	require.Contains(t, body.Message, "HTTP 404")
}

// A missing ratings list still leaves a resolved show to display: the app draws
// an empty graph instead of turning the whole dialog into an error.
func TestGetSeriesGraphHandlerKeepsTheShowWhenRatingsFail(t *testing.T) {
	handler, _, _ := setupTestApp(t)
	stubHTTPClient(t, func(request *http.Request) *http.Response {
		switch request.URL.Path {
		case "/api/shows/search":
			return jsonResponse(http.StatusOK,
				`{"results":[{"id":800001,"name":"Example Series A","popularity":9.5}]}`)
		case "/api/shows/800001":
			return jsonResponse(http.StatusOK,
				`{"id":800001,"name":"Example Series A","first_air_date":"2004-04-07"}`)
		case "/api/shows/800001/season-ratings":
			// A definitive status, so the client does not retry the failure.
			return jsonResponse(http.StatusNotFound, "")
		}
		return jsonResponse(http.StatusNotFound, "")
	})

	recorder := do(t, handler, http.MethodGet, "/api/shows/graph?title=Example%20Series%20A", nil)
	requireStatus(t, recorder, http.StatusOK)
	var series watchlistapi.SeriesGraphSeries
	require.NoError(t, json.Unmarshal(recorder.Body.Bytes(), &series))
	require.Equal(t, int64(800001), series.Show.Id)
	require.Empty(t, series.Seasons, "a failed ratings list is a graph with no seasons, not an error")
}

func TestGetSeriesGraphHandler(t *testing.T) {
	handler, _, _ := setupTestApp(t)
	stubHTTPClient(t, func(request *http.Request) *http.Response {
		switch request.URL.Path {
		case "/api/shows/search":
			return jsonResponse(http.StatusOK, seriesGraphExampleSearch)
		case "/api/shows/800001", "/api/shows/800002":
			id := strings.TrimPrefix(request.URL.Path, "/api/shows/")
			imdb := "tt0000001"
			if id == "800002" {
				imdb = "tt7000007"
			}
			return jsonResponse(http.StatusOK,
				fmt.Sprintf(`{"id":%s,"name":"Example Series A","first_air_date":"2025-10-03","external_ids":{"imdb_id":%q}}`, id, imdb))
		case "/api/shows/800002/season-ratings":
			// Two seasons so progress 1 opens the graph at season 2.
			return jsonResponse(http.StatusOK, `[
			  {"season_number":1,"episodes":[{"episode_number":1,"imdb_rating":8.0}]},
			  {"season_number":2,"episodes":[{"episode_number":1,"imdb_rating":8.5}]}
			]`)
		}
		return jsonResponse(http.StatusNotFound, "")
	})

	recorder := do(t, handler, http.MethodGet,
		"/api/shows/graph?title=Example%20Series%20A&imdb_id=tt7000007&watched_seasons=1", nil)
	requireStatus(t, recorder, http.StatusOK)
	var series watchlistapi.SeriesGraphSeries
	require.NoError(t, json.Unmarshal(recorder.Body.Bytes(), &series))
	require.Equal(t, int64(800002), series.Show.Id)
	require.True(t, *series.Show.ImdbMatched)
	require.Len(t, series.Seasons, 2)
	require.Equal(t, 2, series.StartSeason)
	require.Nil(t, series.Airing, "a non-anime lookup has no AniList schedule")
}

func TestGetSeriesGraphHandlerMergesAniListAiring(t *testing.T) {
	handler, _, _ := setupTestApp(t)
	stubHTTPClient(t, func(request *http.Request) *http.Response {
		switch request.URL.Path {
		case "/api/shows/search":
			return jsonResponse(http.StatusOK,
				`{"results":[{"id":213805,"name":"Example Series A Original Season 2","popularity":9.4}]}`)
		case "/api/shows/213805/season-ratings":
			return jsonResponse(http.StatusOK, `[
			  {"season_number":1,"episodes":[
			    {"episode_number":5,"imdb_rating":7.5},
			    {"episode_number":6,"imdb_rating":7.6}
			  ]}
			]`)
		}
		return jsonResponse(http.StatusNotFound, "")
	})
	firstAiring := time.Now().Add(48 * time.Hour).Unix()
	secondAiring := time.Now().Add(9 * 24 * time.Hour).Unix()
	stubDefaultAniListEndpoint(t, func(op string, _ uint64, _ string) (int, string) {
		if op != "AnimeAiringSchedule" {
			return 0, `{"data":{}}`
		}
		return 0, fmt.Sprintf(`{"data":{"Media":{"id":213805,"idMal":1,"status":"RELEASING","format":"TV",
		  "title":{"romaji":"","english":"Example Series A Season 2"},
		  "nextAiringEpisode":{"airingAt":%d,"episode":7},
		  "airingSchedule":{"pageInfo":{"total":2},"nodes":[
		    {"airingAt":%d,"episode":7},
		    {"airingAt":%d,"episode":8}
		  ]}}}}`, firstAiring, firstAiring, secondAiring)
	})

	recorder := do(t, handler, http.MethodGet,
		"/api/shows/graph?title=Example%20Series%20A%20Original%20Season%202&anime_id=213805", nil)
	requireStatus(t, recorder, http.StatusOK)
	var series watchlistapi.SeriesGraphSeries
	require.NoError(t, json.Unmarshal(recorder.Body.Bytes(), &series))
	require.NotNil(t, series.Airing)
	require.Equal(t, 7, series.Airing.Next.Episode)
	require.Len(t, series.Seasons, 1)
	require.Len(t, series.Seasons[0].Episodes, 4, "episodes 7 and 8 are announced")
	require.True(t, *series.Seasons[0].Episodes[2].Announced)
	require.Equal(t, 7, series.Seasons[0].Episodes[2].EpisodeNumber)
	require.Equal(t, time.Unix(firstAiring, 0).UTC().Format(time.DateOnly),
		*series.Seasons[0].Episodes[2].AirDate)
}

func TestGetSeriesGraphHandlerLooksUpAiringByAnimeTitle(t *testing.T) {
	handler, _, _ := setupTestApp(t)
	stubHTTPClient(t, func(request *http.Request) *http.Response {
		switch request.URL.Path {
		case "/api/shows/search":
			return jsonResponse(http.StatusOK,
				`{"results":[{"id":213805,"name":"Example Series A Original Season 2","popularity":9.4}]}`)
		case "/api/shows/213805/season-ratings":
			return jsonResponse(http.StatusOK,
				`[{"season_number":1,"episodes":[{"episode_number":6,"imdb_rating":7.6}]}]`)
		}
		return jsonResponse(http.StatusNotFound, "")
	})
	airing := time.Now().Add(48 * time.Hour).Unix()
	stubDefaultAniListEndpoint(t, func(op string, _ uint64, _ string) (int, string) {
		switch op {
		case "SearchAnime":
			return 0, `{"data":{"Page":{"media":[{"id":213805,"title":{"romaji":"Example Series A Original Season 2"}}]}}}`
		case "AnimeAiringSchedule":
			return 0, fmt.Sprintf(`{"data":{"Media":{"id":213805,"status":"RELEASING",
			  "title":{"romaji":"","english":"Example Series A Season 2"},
			  "nextAiringEpisode":{"airingAt":%d,"episode":7},
			  "airingSchedule":{"pageInfo":{"total":1},"nodes":[{"airingAt":%d,"episode":7}]}}}}`,
				airing, airing)
		}
		return 0, `{"data":{}}`
	})

	// An anime the watch order could not name an AniList id for still gets its
	// announced episodes, resolved by title.
	recorder := do(t, handler, http.MethodGet,
		"/api/shows/graph?title=Example%20Series%20A%20Original%20Season%202&anime_title=Example%20Series%20A%20Original%20Season%202", nil)
	requireStatus(t, recorder, http.StatusOK)
	var series watchlistapi.SeriesGraphSeries
	require.NoError(t, json.Unmarshal(recorder.Body.Bytes(), &series))
	require.NotNil(t, series.Airing)
	require.Equal(t, 7, series.Airing.Next.Episode)
	require.Len(t, series.Seasons[0].Episodes, 2)
	require.True(t, *series.Seasons[0].Episodes[1].Announced)
}

func TestGetSeriesGraphHandlerRunsAiringInParallelWithRatings(t *testing.T) {
	handler, _, _ := setupTestApp(t)
	airingStarted := make(chan struct{})
	overlap := make(chan bool, 1)
	stubHTTPClient(t, func(request *http.Request) *http.Response {
		switch request.URL.Path {
		case "/api/shows/search":
			return jsonResponse(http.StatusOK,
				`{"results":[{"id":213805,"name":"Example Series A Original Season 2","popularity":9.4}]}`)
		case "/api/shows/213805/season-ratings":
			select {
			case <-airingStarted:
				overlap <- true
			case <-time.After(2 * time.Second):
				overlap <- false
			}
			return jsonResponse(http.StatusOK,
				`[{"season_number":1,"episodes":[{"episode_number":6,"imdb_rating":7.6}]}]`)
		}
		return jsonResponse(http.StatusNotFound, "")
	})

	firstAiring := time.Now().Add(48 * time.Hour).Unix()
	var airingOnce sync.Once
	stubDefaultAniListEndpoint(t, func(op string, _ uint64, _ string) (int, string) {
		if op != "AnimeAiringSchedule" {
			return 0, `{"data":{}}`
		}
		airingOnce.Do(func() { close(airingStarted) })
		return 0, fmt.Sprintf(`{"data":{"Media":{"id":213805,"idMal":1,"status":"RELEASING","format":"TV",
		  "title":{"romaji":"","english":"Example Series A Season 2"},
		  "nextAiringEpisode":{"airingAt":%d,"episode":7},
		  "airingSchedule":{"pageInfo":{"total":1},"nodes":[{"airingAt":%d,"episode":7}]}}}}`,
			firstAiring, firstAiring)
	})

	recorder := do(t, handler, http.MethodGet,
		"/api/shows/graph?title=Example%20Series%20A%20Original%20Season%202&anime_id=213805", nil)
	requireStatus(t, recorder, http.StatusOK)
	require.True(t, <-overlap, "AniList airing must start before season ratings returns")
	var series watchlistapi.SeriesGraphSeries
	require.NoError(t, json.Unmarshal(recorder.Body.Bytes(), &series))
	require.NotNil(t, series.Airing)
	require.Len(t, series.Seasons, 1)
	require.Len(t, series.Seasons[0].Episodes, 2)
	require.True(t, *series.Seasons[0].Episodes[1].Announced)
}

func TestGetSeriesGraphHandlerReportsNoMatch(t *testing.T) {
	handler, _, _ := setupTestApp(t)
	stubHTTPClient(t, func(*http.Request) *http.Response {
		return jsonResponse(http.StatusOK, `{"results":[]}`)
	})

	recorder := do(t, handler, http.MethodGet, "/api/shows/graph?title=Unfindable%20Title", nil)
	requireStatus(t, recorder, http.StatusBadGateway)
	var apiError watchlistapi.ApiError
	require.NoError(t, json.Unmarshal(recorder.Body.Bytes(), &apiError))
	require.Equal(t, string(core.ApiErrorSeriesgraphNotFound), apiError.Code)
}
