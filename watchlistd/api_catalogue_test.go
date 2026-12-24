// Endpoint tests for the provider-backed catalogue searches.

package watchlist

import (
	"net/http"
	"net/http/httptest"
	"strings"
	"testing"

	catalogue "github.com/actions-bot-builder/dotfiles/watchlistd/catalogue"
	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
	"github.com/stretchr/testify/assert"
	"github.com/stretchr/testify/require"
)

// stubOpenLibrarySearch points the client at a local search endpoint. The client
// is built on the request that first needs it, so the URL var is set here rather
// than on a server the test cannot reach.
func stubOpenLibrarySearch(t *testing.T, handler http.HandlerFunc) {
	t.Helper()
	server := httptest.NewServer(handler)
	t.Cleanup(server.Close)
	previous := catalogue.DefaultOpenLibrarySearchURL
	catalogue.DefaultOpenLibrarySearchURL = server.URL
	t.Cleanup(func() { catalogue.DefaultOpenLibrarySearchURL = previous })
}

func TestSearchBooksEndpointMapsOpenLibraryResults(t *testing.T) {
	var requested string
	stubOpenLibrarySearch(t, func(w http.ResponseWriter, r *http.Request) {
		requested = r.URL.Query().Encode()
		w.Header().Set("Content-Type", "application/json")
		_, _ = w.Write([]byte(`{"docs":[
			{"key":"/works/OL893415W","title":" Example Novel C ","author_name":["Example Author A"],
			 "first_publish_year":1965,"number_of_pages_median":412,"cover_i":123},
			{"key":"","title":"Dropped: no catalogue key"},
			{"key":"/works/OL1W","title":"  "},
			{"key":"/books/OL2M","title":"Edition Without Author"}
		]}`))
	})
	handler, _, _ := setupTestApp(t)

	recorder := do(t, handler, http.MethodGet, "/api/books/search?q=sample", nil)
	requireStatus(t, recorder, http.StatusOK)

	results := decodeJSON[[]watchlistapi.BookSearchResult](t, recorder)
	require.Len(t, results, 2, "a doc with no key or blank title has nothing to show")
	require.Equal(t, "ol:OL893415W", results[0].Id)
	require.Equal(t, "Example Novel C", results[0].Title, "the title is trimmed")
	require.Equal(t, "Example Author A", *results[0].Author)
	require.Equal(t, 1965, *results[0].FirstPublishYear)
	require.Equal(t, 412, *results[0].PageCount)
	require.Equal(t, "https://covers.openlibrary.org/b/id/123-L.jpg", *results[0].CoverUrl)

	// The edition form of the key is unwrapped the same way the work form is.
	require.Equal(t, "ol:OL2M", results[1].Id)
	require.Nil(t, results[1].Author, "an unnamed author stays absent, not empty")
	require.Nil(t, results[1].FirstPublishYear)
	require.Nil(t, results[1].CoverUrl)

	require.Contains(t, requested, "q=sample")
	require.Contains(t, requested, "limit=10")
	require.Contains(t, requested, "fields=key")
}

// A query the catalogue rejects is not worth retrying, so the endpoint reports
// the provider's answer rather than the first retry's timeout.
func TestSearchBooksEndpointReportsProviderFailure(t *testing.T) {
	var calls int
	stubOpenLibrarySearch(t, func(w http.ResponseWriter, _ *http.Request) {
		calls++
		w.WriteHeader(http.StatusNotFound)
	})
	handler, _, _ := setupTestApp(t)

	recorder := do(t, handler, http.MethodGet, "/api/books/search?q=missing", nil)
	requireStatus(t, recorder, http.StatusBadGateway)
	require.Equal(t, 1, calls, "a 404 is final; only a transient status is retried")
	body := decodeJSON[watchlistapi.BadGatewayJSONResponse](t, recorder)
	require.Equal(t, string(core.ApiErrorOpenlibraryError), body.Code)
	require.Contains(t, body.Message, "HTTP 404")
}

// `q` passes the contract's minLength as a single space, so the handler's own
// trim is what refuses it.
func TestSearchBooksEndpointRejectsABlankQuery(t *testing.T) {
	handler, _, _ := setupTestApp(t)

	recorder := do(t, handler, http.MethodGet, "/api/books/search?q=%20", nil)
	requireStatus(t, recorder, http.StatusBadGateway)
	body := decodeJSON[watchlistapi.BadGatewayJSONResponse](t, recorder)
	require.Equal(t, string(core.ApiErrorInvalidQuery), body.Code)
}

// stubAniListCatalogue points the AniList client at a local GraphQL endpoint and
// returns the operations it was asked for, in order. The handler builds its
// client lazily, so the endpoint var is set before the request, not after.
func stubAniListCatalogue(t *testing.T, fn func(op string, id uint64) (int, string)) *[]string {
	t.Helper()
	operations := make([]string, 0, 2)
	stubDefaultAniListEndpoint(t, func(op string, id uint64, _ string) (int, string) {
		operations = append(operations, op)
		return fn(op, id)
	})
	return &operations
}

// The dialog renders whatever AniList recommends, so every contract member the
// answer fills is mapped and a row AniList deleted is dropped rather than shown
// as an empty card.
func TestGetAnimeRecommendationsEndpointMapsTheAniListAnswer(t *testing.T) {
	stubAniListCatalogue(t, func(op string, id uint64) (int, string) {
		if op != "AnimeRecommendations" || id != 154587 {
			return 0, `{}`
		}
		return 0, `{"data":{"Media":{"recommendations":{"nodes":[
			{"rating":150,"mediaRecommendation":{
				"id":930061,"idMal":930061,"siteUrl":"https://anilist.co/anime/930061",
				"averageScore":90,"format":"TV","genres":["Action","Adventure"],
				"title":{"romaji":"Example Series R Original","english":"Example Series R"},
				"coverImage":{"large":"https://img.test/hxh.jpg","medium":"https://img.test/hxh_med.jpg"}}},
			{"rating":25,"mediaRecommendation":{"id":0,"title":{"romaji":"Deleted entry"}}}
		]}}}}`
	})
	handler, _, _ := setupTestApp(t)

	recorder := do(t, handler, http.MethodGet, "/api/anime/recommendations?id=154587", nil)
	requireStatus(t, recorder, http.StatusOK)
	assert.JSONEq(t, `[
		{"id":930061,"id_mal":930061,"title":"Example Series R",
		 "title_romaji":"Example Series R Original","title_english":"Example Series R",
		 "cover_image_url":"https://img.test/hxh.jpg","average_score":90,"rating":150,
		 "format":"TV","site_url":"https://anilist.co/anime/930061","genres":["Action","Adventure"],
		 "in_watchlist":false,"target_url":"https://myanimelist.net/anime/930061"}
	]`, recorder.Body.String(), "a deleted recommendation is not a card")
}

// An english title is what the app shows; AniList answers a romaji-only entry
// with no english name, and the row must still be usable.
func TestGetAnimeRecommendationsEndpointFallsBackToTheRomajiTitle(t *testing.T) {
	stubAniListCatalogue(t, func(op string, _ uint64) (int, string) {
		if op != "AnimeRecommendations" {
			return 0, `{}`
		}
		return 0, `{"data":{"Media":{"recommendations":{"nodes":[
			{"rating":40,"mediaRecommendation":{"id":136,"averageScore":78,
				"title":{"romaji":"Example Series F"},
				"coverImage":{"medium":"https://img.test/example-series-f_med.jpg"}}}
		]}}}}`
	})
	handler, _, _ := setupTestApp(t)

	recorder := do(t, handler, http.MethodGet, "/api/anime/recommendations?id=154587", nil)
	requireStatus(t, recorder, http.StatusOK)

	recommendations := decodeJSON[[]watchlistapi.AnimeRecommendation](t, recorder)
	require.Len(t, recommendations, 1)
	rec := recommendations[0]
	assert.Equal(t, "Example Series F", rec.Title)
	assert.Equal(t, "Example Series F", *rec.TitleRomaji)
	assert.Equal(t, "https://img.test/example-series-f_med.jpg", *rec.CoverImageUrl,
		"the medium cover is the fallback when AniList has no large one")
	assert.Nil(t, rec.Genres, "an answer without genres leaves the member out, not empty")
	assert.NotContains(t, recorder.Body.String(), "genres",
		"a recommendation with no genres must not emit an empty or null member")
}

// The contract only promises an id or a title, so a title-only call has to spend
// the search request first and then ask for the resolved id's recommendations.
func TestGetAnimeRecommendationsEndpointResolvesATitleFirst(t *testing.T) {
	var recommendationIDs []uint64
	operations := stubAniListCatalogue(t, func(op string, id uint64) (int, string) {
		switch op {
		case "SearchAnime":
			return 0, `{"data":{"Page":{"media":[{"id":930061,
				"title":{"romaji":"Example Series R","english":"Example Series R"}}]}}}`
		case "AnimeRecommendations":
			recommendationIDs = append(recommendationIDs, id)
			return 0, `{"data":{"Media":{"recommendations":{"nodes":[
				{"rating":150,"mediaRecommendation":{"id":154587,"title":{"english":"Example Series F"}}}
			]}}}}`
		}
		return 0, `{}`
	})
	handler, _, _ := setupTestApp(t)

	recorder := do(t, handler, http.MethodGet, "/api/anime/recommendations?title=Example%20Series%20R", nil)
	requireStatus(t, recorder, http.StatusOK)

	assert.Equal(t, []string{"SearchAnime", "AnimeRecommendations"}, *operations)
	assert.Equal(t, []uint64{930061}, recommendationIDs,
		"the resolved id, not the title, is what AniList is asked about")
	require.Len(t, decodeJSON[[]watchlistapi.AnimeRecommendation](t, recorder), 1)
}

// Neither parameter, or a title AniList does not know, answers an empty list and
// spends nothing on recommendations: the member is an array in the contract, so
// the body must be [] rather than null.
func TestGetAnimeRecommendationsEndpointReturnsAnEmptyArrayWithoutAnID(t *testing.T) {
	operations := stubAniListCatalogue(t, func(op string, _ uint64) (int, string) {
		if op == "SearchAnime" {
			return 0, `{"data":{"Page":{"media":[]}}}`
		}
		return 0, `{}`
	})
	handler, _, _ := setupTestApp(t)

	for _, target := range []string{
		"/api/anime/recommendations",
		"/api/anime/recommendations?title=Unknown%20Show",
	} {
		recorder := do(t, handler, http.MethodGet, target, nil)
		requireStatus(t, recorder, http.StatusOK)
		assert.Equal(t, "[]", strings.TrimSpace(recorder.Body.String()), target)
	}
	assert.NotContains(t, *operations, "AnimeRecommendations",
		"an unresolved title is a miss, not a request for id zero")
}

// A provider failure is reported as one, rather than as an empty list the UI
// would show as "no recommendations".
func TestGetAnimeRecommendationsEndpointReportsAniListFailures(t *testing.T) {
	stubAniListCatalogue(t, func(op string, _ uint64) (int, string) {
		if op == "AnimeRecommendations" {
			return 0, `{"errors":[{"message":"Too many requests"}]}`
		}
		return 0, `{}`
	})
	handler, _, _ := setupTestApp(t)

	recorder := do(t, handler, http.MethodGet, "/api/anime/recommendations?id=154587", nil)
	requireStatus(t, recorder, http.StatusBadGateway)
	body := decodeJSON[watchlistapi.BadGatewayJSONResponse](t, recorder)
	assert.Equal(t, string(core.ApiErrorAniList), body.Code)
	assert.Contains(t, body.Message, "Too many requests")
}

// Both searches refuse a query that is only whitespace before they spend a
// request, and report an AniList outage as one.
func TestAnimeCatalogueSearchesRejectBlankQueries(t *testing.T) {
	operations := stubAniListCatalogue(t, func(string, uint64) (int, string) { return 0, `{}` })
	handler, _, _ := setupTestApp(t)

	for _, target := range []string{"/api/anime/search?q=%20", "/api/reading/search?q=%20"} {
		recorder := do(t, handler, http.MethodGet, target, nil)
		requireStatus(t, recorder, http.StatusBadGateway)
		body := decodeJSON[watchlistapi.BadGatewayJSONResponse](t, recorder)
		assert.Equal(t, string(core.ApiErrorInvalidQuery), body.Code, target)
	}
	assert.Empty(t, *operations, "a blank query must not reach AniList")
}

func TestSearchAnimeUsesRomajiAndOmitsZeroMALID(t *testing.T) {
	stubAniListCatalogue(t, func(op string, _ uint64) (int, string) {
		if op != "SearchAnime" {
			return 0, `{}`
		}
		return 0, `{"data":{"Page":{"media":[{"id":42,"idMal":0,"siteUrl":"https://anilist.co/anime/42","title":{"romaji":"Example Series F","english":""}}]}}}`
	})
	handler, _, _ := setupTestApp(t)

	recorder := do(t, handler, http.MethodGet, "/api/anime/search?q=example-series-f", nil)
	requireStatus(t, recorder, http.StatusOK)
	results := decodeJSON[[]watchlistapi.AnimeSearchResult](t, recorder)
	require.Len(t, results, 1)
	assert.Equal(t, "Example Series F", results[0].Title)
	assert.Nil(t, results[0].IdMal)
	assert.NotContains(t, recorder.Body.String(), `"id_mal":0`)
}

func TestAnimeCatalogueSearchesReportAniListFailures(t *testing.T) {
	stubAniListCatalogue(t, func(string, uint64) (int, string) {
		return 0, `{"errors":[{"message":"Too many requests"}]}`
	})
	handler, _, _ := setupTestApp(t)

	for _, target := range []string{"/api/anime/search?q=example-series-f", "/api/reading/search?q=example-novel-x"} {
		recorder := do(t, handler, http.MethodGet, target, nil)
		requireStatus(t, recorder, http.StatusBadGateway)
		body := decodeJSON[watchlistapi.BadGatewayJSONResponse](t, recorder)
		assert.Equal(t, string(core.ApiErrorAniList), body.Code, target)
		assert.Contains(t, body.Message, "Too many requests", target)
	}
}
