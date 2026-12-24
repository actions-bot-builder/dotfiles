package watchlist

import (
	"context"
	"encoding/json"
	"net/http"
	"testing"

	catalogue "github.com/actions-bot-builder/dotfiles/watchlistd/catalogue"
	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
	"github.com/stretchr/testify/require"
)

const imdbSuggestionFixture = `{"d":[
  {"id":"tt0386676","l":"The Office","q":"TV series","qid":"tvseries","y":2005,"s":"Steve Carell, Jenna Fischer","i":{"imageUrl":"https://m.media-amazon.com/office.jpg"}},
  {"id":"tt1234567","l":"The Office Movie","q":"Movie","qid":"movie","y":2015},
  {"id":"nm0000123","l":"Someone","q":"Actor","qid":"name"},
  {"id":"tt9999999","l":"The Office Special","q":"TV movie","qid":"tvmovie","y":2020,"i":{"imageUrl":"https://m.media-amazon.com/special.jpg"}}
]}`

func stubImdb(t *testing.T, handler func(*http.Request) *http.Response) *catalogue.ImdbClient {
	t.Helper()
	client := catalogue.NewImdbClient()
	client.BaseURL = "https://imdb.test/suggestion"
	client.BaseDelay = 0
	stubHTTPClient(t, handler)
	return client
}

func TestImdbSearchMapsSuggestions(t *testing.T) {
	var gotPath string
	client := stubImdb(t, func(request *http.Request) *http.Response {
		gotPath = request.URL.EscapedPath()
		return jsonResponse(http.StatusOK, imdbSuggestionFixture)
	})

	results, err := client.Search(context.Background(), "  The Office  ")
	require.NoError(t, err)
	// The label starts the URL section; the query is lower-cased and escaped.
	require.Equal(t, "/suggestion/t/the%20office.json", gotPath)

	require.Len(t, results, 3)
	require.Equal(t, "tt0386676", results[0].ImdbId)
	require.Equal(t, "The Office", results[0].Title)
	require.Equal(t, "TV series", *results[0].Type)
	require.Equal(t, 2005, *results[0].Year)
	require.Equal(t, "Steve Carell, Jenna Fischer", *results[0].Cast)
	require.False(t, *results[0].IsMovie)
	require.Nil(t, results[1].ImageUrl)
	require.True(t, *results[1].IsMovie)
	// "tvmovie" is a movie even though the displayed type says TV.
	require.True(t, *results[2].IsMovie)
}

// The suggestion endpoint's first path segment is the lower-cased first rune,
// or "x" when it is neither a letter nor a digit.
func TestImdbSearchUsesTheFirstRuneAsTheSuggestionSection(t *testing.T) {
	for _, tc := range []struct {
		query string
		want  string
	}{
		{"1984", "/suggestion/1/1984.json"},
		{"The Office", "/suggestion/t/the%20office.json"},
		{"#hashtag", "/suggestion/x/%23hashtag.json"},
	} {
		t.Run(tc.query, func(t *testing.T) {
			var gotPath string
			client := stubImdb(t, func(request *http.Request) *http.Response {
				gotPath = request.URL.EscapedPath()
				return jsonResponse(http.StatusOK, `{"d":[]}`)
			})
			_, err := client.Search(context.Background(), tc.query)
			require.NoError(t, err)
			require.Equal(t, tc.want, gotPath)
		})
	}
}

func TestImdbSearchFallsBackToTheTypeWhenQidIsMissing(t *testing.T) {
	client := stubImdb(t, func(*http.Request) *http.Response {
		return jsonResponse(http.StatusOK,
			`{"d":[{"id":"tt1","l":"Feature Film","q":"Feature film"}]}`)
	})

	results, err := client.Search(context.Background(), "Feature")
	require.NoError(t, err)
	require.Len(t, results, 1)
	require.True(t, *results[0].IsMovie)
}

func TestImdbMediaTypeClassifiesCatalogKinds(t *testing.T) {
	for _, tc := range []struct {
		name      string
		qid       string
		mediaType string
		want      catalogue.ImdbResultKind
	}{
		{"movie qid", "movie", "Movie", catalogue.ImdbResultKindMovie},
		{"tv movie qid", "tvmovie", "TV movie", catalogue.ImdbResultKindMovie},
		{"tv series qid", "tvseries", "TV series", catalogue.ImdbResultKindTV},
		{"video game qid", "videogame", "Video game", catalogue.ImdbResultKindGame},
		{"game display value", "", "Game", catalogue.ImdbResultKindGame},
		{"video qid", "video", "Video", catalogue.ImdbResultKindVideo},
		{"video display value", "", "Video", catalogue.ImdbResultKindVideo},
		{"short qid", "short", "Short", catalogue.ImdbResultKindShort},
		{"display fallback", "", "Feature film", catalogue.ImdbResultKindMovie},
		{"tv display fallback", "", "TV mini series", catalogue.ImdbResultKindTV},
		{"not a title kind", "name", "Actor", ""},
	} {
		t.Run(tc.name, func(t *testing.T) {
			require.Equal(t, tc.want, catalogue.ImdbMediaType(tc.qid, tc.mediaType))
		})
	}
}

func TestImdbArtworkCarriesPosterAndKind(t *testing.T) {
	client := stubImdb(t, func(*http.Request) *http.Response {
		return jsonResponse(http.StatusOK, `{"d":[
  {"id":"tt7000000","l":"A Movie","q":"Movie","qid":"movie","y":1982,"i":{"imageUrl":"https://m.media-amazon.com/movie.jpg"}},
  {"id":"tt7000003","l":"A Show","q":"TV Series","qid":"tvseries","y":2024,"i":{"imageUrl":"https://m.media-amazon.com/tv.jpg"}},
  {"id":"tt7000001","l":"A Game","qid":"videogame","y":1997,"i":{"imageUrl":"https://m.media-amazon.com/game.jpg"}},
  {"id":"tt7000002","l":"A Short","q":"Short","qid":"short","y":2017,"i":{"imageUrl":"https://m.media-amazon.com/short.jpg"}},
  {"id":"tt7000004","l":"A Video","q":"Video","qid":"video","y":2001,"i":{"imageUrl":"https://m.media-amazon.com/video.jpg"}}
]}`)
	})

	movie, err := client.Artwork(context.Background(), "tt7000000", "")
	require.NoError(t, err)
	require.Equal(t, "https://m.media-amazon.com/movie.jpg", movie.PosterURL)
	require.Equal(t, "A Movie", movie.Title)
	require.Equal(t, catalogue.ImdbResultKindMovie, movie.Type)
	require.Equal(t, 1982, movie.Year)

	tv, err := client.Artwork(context.Background(), "tt7000003", "")
	require.NoError(t, err)
	require.Equal(t, "https://m.media-amazon.com/tv.jpg", tv.PosterURL)
	require.Equal(t, catalogue.ImdbResultKindTV, tv.Type)
	require.Equal(t, 2024, tv.Year)

	game, err := client.Artwork(context.Background(), "tt7000001", "")
	require.NoError(t, err)
	require.Equal(t, "https://m.media-amazon.com/game.jpg", game.PosterURL)
	require.Equal(t, catalogue.ImdbResultKindGame, game.Type)

	short, err := client.Artwork(context.Background(), "tt7000002", "")
	require.NoError(t, err)
	require.Equal(t, "https://m.media-amazon.com/short.jpg", short.PosterURL)
	require.Equal(t, catalogue.ImdbResultKindShort, short.Type)
	require.Equal(t, 2017, short.Year)

	video, err := client.Artwork(context.Background(), "tt7000004", "")
	require.NoError(t, err)
	require.Equal(t, "https://m.media-amazon.com/video.jpg", video.PosterURL)
	require.Equal(t, catalogue.ImdbResultKindVideo, video.Type)
	require.Equal(t, 2001, video.Year)
}

func TestImdbSearchRetriesATransientFailure(t *testing.T) {
	attempts := 0
	client := stubImdb(t, func(*http.Request) *http.Response {
		attempts++
		if attempts == 1 {
			return jsonResponse(http.StatusInternalServerError, "")
		}
		return jsonResponse(http.StatusOK, `{"d":[{"id":"tt1","l":"Show","q":"TV series"}]}`)
	})

	results, err := client.Search(context.Background(), "Show")
	require.NoError(t, err)
	require.Len(t, results, 1)
	require.Equal(t, 2, attempts)
}

func TestImdbSearchCachesRepeatedQueries(t *testing.T) {
	calls := 0
	client := stubImdb(t, func(*http.Request) *http.Response {
		calls++
		return jsonResponse(http.StatusOK, imdbSuggestionFixture)
	})

	_, err := client.Search(context.Background(), "The Office")
	require.NoError(t, err)
	_, err = client.Search(context.Background(), "the office")
	require.NoError(t, err)
	require.Equal(t, 1, calls)
}

func TestImdbPosterPrefersTheMatchingId(t *testing.T) {
	client := stubImdb(t, func(*http.Request) *http.Response {
		return jsonResponse(http.StatusOK, imdbSuggestionFixture)
	})

	image, err := client.PosterURL(context.Background(), "tt9999999", "The Office")
	require.NoError(t, err)
	require.Equal(t, "https://m.media-amazon.com/special.jpg", image)

	// A title another entry answers to must never supply its poster: without the
	// id in the answer the title has no artwork we can trust.
	image, err = client.PosterURL(context.Background(), "tt0000000", "The Office")
	require.NoError(t, err)
	require.Empty(t, image)
}

func TestImdbPosterWithoutAnIdUsesTheFirstNamedTitle(t *testing.T) {
	client := stubImdb(t, func(*http.Request) *http.Response {
		return jsonResponse(http.StatusOK, imdbSuggestionFixture)
	})

	// A bookmark import names only the title, so its first match is all there is
	// to key the artwork on.
	image, err := client.PosterURL(context.Background(), "", "The Office")
	require.NoError(t, err)
	require.Equal(t, "https://m.media-amazon.com/office.jpg", image)
}

func TestImdbPosterLooksUpABareId(t *testing.T) {
	var gotPath string
	client := stubImdb(t, func(request *http.Request) *http.Response {
		gotPath = request.URL.EscapedPath()
		return jsonResponse(http.StatusOK, imdbSuggestionFixture)
	})

	image, err := client.PosterURL(context.Background(), "TT0386676", "")
	require.NoError(t, err)
	require.Equal(t, "/suggestion/t/tt0386676.json", gotPath)
	require.Equal(t, "https://m.media-amazon.com/office.jpg", image)
}

func TestSearchImdbHandler(t *testing.T) {
	handler, _, _ := setupTestApp(t)
	stubHTTPClient(t, func(request *http.Request) *http.Response {
		require.Equal(t, "/suggestion/t/the%20office.json", request.URL.EscapedPath())
		return jsonResponse(http.StatusOK, imdbSuggestionFixture)
	})

	recorder := do(t, handler, http.MethodGet, "/api/imdb/search?q=The%20Office", nil)
	requireStatus(t, recorder, http.StatusOK)
	var results []watchlistapi.ImdbSearchResult
	require.NoError(t, json.Unmarshal(recorder.Body.Bytes(), &results))
	require.Len(t, results, 3)
	require.Equal(t, "tt0386676", results[0].ImdbId)
	require.False(t, *results[0].IsMovie)
}

// A single space passes the contract's minLength, so the handler's own trim is
// what refuses a blank query.
func TestSearchImdbHandlerRejectsABlankQuery(t *testing.T) {
	handler, _, _ := setupTestApp(t)

	recorder := do(t, handler, http.MethodGet, "/api/imdb/search?q=%20", nil)
	requireStatus(t, recorder, http.StatusBadGateway)
	body := decodeJSON[watchlistapi.BadGatewayJSONResponse](t, recorder)
	require.Equal(t, string(core.ApiErrorInvalidQuery), body.Code)
}

// An IMDb failure is reported as an IMDb failure, and a definitive status is not
// retried: the endpoint answers the provider's 404 instead of a timeout's reason.
func TestSearchImdbHandlerReportsProviderFailure(t *testing.T) {
	var calls int
	handler, _, _ := setupTestApp(t)
	stubHTTPClient(t, func(*http.Request) *http.Response {
		calls++
		return jsonResponse(http.StatusNotFound, "")
	})

	recorder := do(t, handler, http.MethodGet, "/api/imdb/search?q=missing", nil)
	requireStatus(t, recorder, http.StatusBadGateway)
	require.Equal(t, 1, calls, "a 404 is final; only a transient status is retried")
	body := decodeJSON[watchlistapi.BadGatewayJSONResponse](t, recorder)
	require.Equal(t, string(core.ApiErrorImdbError), body.Code)
	require.Contains(t, body.Message, "HTTP 404")
}

func TestGetImdbPosterHandler(t *testing.T) {
	handler, _, _ := setupTestApp(t)
	var gotPath string
	stubHTTPClient(t, func(request *http.Request) *http.Response {
		gotPath = request.URL.EscapedPath()
		return jsonResponse(http.StatusOK, imdbSuggestionFixture)
	})

	recorder := do(t, handler, http.MethodGet,
		"/api/imdb/poster?imdb_id=tt0386676&title=The%20Office", nil)
	require.Equal(t, "/suggestion/t/tt0386676.json", gotPath,
		"the id names the catalog entry; the title is only a hint")
	requireStatus(t, recorder, http.StatusOK)
	var poster watchlistapi.ImdbPoster
	require.NoError(t, json.Unmarshal(recorder.Body.Bytes(), &poster))
	require.Equal(t, "https://m.media-amazon.com/office.jpg", *poster.ImageUrl)
}

// Neither a bare id nor a title leaves nothing to look up, which is a caller
// mistake rather than an IMDb outage.
func TestGetImdbPosterHandlerRejectsAnEmptyLookup(t *testing.T) {
	handler, _, _ := setupTestApp(t)

	recorder := do(t, handler, http.MethodGet, "/api/imdb/poster", nil)
	requireStatus(t, recorder, http.StatusBadGateway)
	body := decodeJSON[watchlistapi.BadGatewayJSONResponse](t, recorder)
	require.Equal(t, string(core.ApiErrorInvalidQuery), body.Code)
}

// A poster lookup that IMDb cannot answer is reported with the IMDb code, so the
// app hides the image instead of treating it as a missing item.
func TestGetImdbPosterHandlerReportsProviderFailure(t *testing.T) {
	handler, _, _ := setupTestApp(t)
	stubHTTPClient(t, func(*http.Request) *http.Response {
		return jsonResponse(http.StatusNotFound, "")
	})

	recorder := do(t, handler, http.MethodGet, "/api/imdb/poster?imdb_id=tt0386676", nil)
	requireStatus(t, recorder, http.StatusBadGateway)
	body := decodeJSON[watchlistapi.BadGatewayJSONResponse](t, recorder)
	require.Equal(t, string(core.ApiErrorImdbError), body.Code)
	require.Contains(t, body.Message, "HTTP 404")
}
