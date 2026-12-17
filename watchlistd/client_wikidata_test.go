package watchlist

import (
	"context"
	"net/http"
	"testing"
	"time"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
	"github.com/stretchr/testify/require"
)

const wikidataSearchFixture = `{"query":{"search":[{"title":"Q1079"}]}}`

const wikidataSparqlFixture = `{"results":{"bindings":[
  {"relation":{"type":"literal","value":"sequel"},"imdbId":{"type":"literal","value":"tt9243946"},"relatedLabel":{"type":"literal","value":"El Camino: A Example Series B Movie"},"pubDate":{"type":"literal","value":"+2019-10-11T00:00:00Z"},"inst":{"type":"uri","value":"http://www.wikidata.org/entity/Q11424"}},
  {"relation":{"type":"literal","value":"spinoff"},"imdbId":{"type":"literal","value":"tt9000002"},"relatedLabel":{"type":"literal","value":"Example Series B Side Story"},"inst":{"type":"uri","value":"http://www.wikidata.org/entity/Q5398426"}},
  {"relation":{"type":"literal","value":"franchise"},"imdbId":{"type":"literal","value":"tt9000002"},"relatedLabel":{"type":"literal","value":"Example Series B Side Story"}},
  {"relation":{"type":"literal","value":"franchise"},"imdbId":{"type":"literal","value":"tt9243946"},"relatedLabel":{"type":"literal","value":"El Camino: A Example Series B Movie"}},
  {"relation":{"type":"literal","value":"sequel"},"imdbId":{"type":"literal","value":"tt9000001"},"relatedLabel":{"type":"literal","value":"Example Series B"}},
  {"relation":{"type":"literal","value":"prequel"},"imdbId":{"type":"literal","value":"tt20516438"},"relatedLabel":{"type":"literal","value":"Slippin' Jimmy"},"pubDate":{"type":"literal","value":"+2022-04-18T00:00:00Z"}}
]}}`

func stubWikidata(t *testing.T, handler func(*http.Request) *http.Response) *wikidataClient {
	t.Helper()
	stubHTTPClient(t, handler)
	client := newWikidataClient(nil)
	client.apiURL = "https://wikidata.test/api.php"
	client.sparqlURLs = []string{"https://qlever.test/sparql", "https://wdqs.test/sparql"}
	client.baseDelay = 0
	return client
}

func TestWikidataRelatedTitlesResolveRelationsAndDedupe(t *testing.T) {
	var seen []string
	client := stubWikidata(t, func(request *http.Request) *http.Response {
		seen = append(seen, request.URL.Host)
		require.Equal(t, wikidataUserAgent, request.Header.Get("User-Agent"))
		switch request.URL.Host {
		case "wikidata.test":
			require.Equal(t, "haswbstatement:P345=tt9000001", request.URL.Query().Get("srsearch"))
			return jsonResponse(http.StatusOK, wikidataSearchFixture)
		case "qlever.test":
			require.Equal(t, "application/sparql-results+json", request.Header.Get("Accept"))
			require.Contains(t, request.URL.Query().Get("query"), "wd:Q1079")
			return jsonResponse(http.StatusOK, wikidataSparqlFixture)
		}
		return jsonResponse(http.StatusNotFound, "")
	})
	client.resolveArtwork = func(_ context.Context, imdbID, _ string) (imdbArtwork, error) {
		return imdbArtwork{PosterURL: "https://img.test/" + imdbID + ".jpg"}, nil
	}

	results, err := client.FetchRelatedTitles(context.Background(),
		MediaItem{ID: "tt9000001", Title: "Example Series B", Type: MediaTypeTV})
	require.NoError(t, err)

	// The QID lookup runs first; only the first SPARQL endpoint is needed.
	require.Equal(t, []string{"wikidata.test", "qlever.test"}, seen)

	require.Len(t, results, 3)
	require.Equal(t, "tt9243946", results[0].Id)
	require.Equal(t, string(wikidataRelationSequel), results[0].Relation)
	require.Equal(t, "El Camino: A Example Series B Movie", results[0].Title)
	require.Equal(t, 2019, *results[0].Year)
	require.Equal(t, string(wikidataMediaTypeMovie), *results[0].Type)
	require.Equal(t, "https://img.test/tt9243946.jpg", *results[0].PosterUrl)
	require.Equal(t, "2019-10-11", *results[0].ReleaseDate,
		"the publication date arrives with the relation and costs no extra request")

	require.Equal(t, "tt20516438", results[1].Id)
	require.Equal(t, string(wikidataRelationPrequel), results[1].Relation)
	require.Equal(t, 2022, *results[1].Year)
	require.Equal(t, "2022-04-18", *results[1].ReleaseDate)

	require.Equal(t, "tt9000002", results[2].Id)
	require.Equal(t, string(wikidataRelationSpinOff), results[2].Relation, "a relation beats the franchise it belongs to")
	require.Equal(t, string(wikidataMediaTypeTV), *results[2].Type)
	require.Nil(t, results[2].Year)
	require.Nil(t, results[2].ReleaseDate, "a title without a publication date stays dateless")

	// The queried title never lists itself.
	for _, result := range results {
		require.NotEqual(t, "tt9000001", result.Id)
	}
}

func TestWikidataRelatedQueryExcludesSeriesEpisodes(t *testing.T) {
	var query string
	client := stubWikidata(t, func(request *http.Request) *http.Response {
		switch request.URL.Host {
		case "wikidata.test":
			return jsonResponse(http.StatusOK, wikidataSearchFixture)
		case "qlever.test":
			query = request.URL.Query().Get("query")
			return jsonResponse(http.StatusOK, `{"results":{"bindings":[]}}`)
		}
		return jsonResponse(http.StatusNotFound, "")
	})

	_, err := client.FetchRelatedTitles(context.Background(),
		MediaItem{ID: "tt0182576", Title: "Family Guy", Type: MediaTypeTV})
	require.NoError(t, err)
	require.Contains(t, query, "FILTER NOT EXISTS { ?related wdt:P31/wdt:P279* wd:Q21191270 }")
}

func TestWikidataUsesTheSlowSparqlClient(t *testing.T) {
	previousWikidata, previousShared := wikidataHTTPClient, httpClient
	t.Cleanup(func() { wikidataHTTPClient, httpClient = previousWikidata, previousShared })
	wikidataHTTPClient = &http.Client{
		Timeout: previousWikidata.Timeout,
		Transport: roundTripFunc(func(*http.Request) *http.Response {
			return jsonResponse(http.StatusOK, `{"query":{"search":[]}}`)
		}),
	}
	// The shared client carries TVMaze's budget; reaching it here must fail.
	httpClient = &http.Client{Transport: roundTripFunc(func(*http.Request) *http.Response {
		return jsonResponse(http.StatusInternalServerError, "")
	})}
	client := newWikidataClient(nil)
	client.apiURL = "https://wikidata.test/api.php"

	_, err := client.resolveQID(context.Background(), "tt0182576")

	require.NoError(t, err)
	require.GreaterOrEqual(t, wikidataHTTPClient.Timeout, 45*time.Second,
		"the query takes ~20s; the 15s TVMaze budget fails every title")
}

func TestWikidataRateLimitSkipsTheRetry(t *testing.T) {
	calls := map[string]int{}
	client := stubWikidata(t, func(request *http.Request) *http.Response {
		calls[request.URL.Host]++
		switch request.URL.Host {
		case "wikidata.test":
			return jsonResponse(http.StatusOK, wikidataSearchFixture)
		case "qlever.test":
			return jsonResponse(http.StatusTooManyRequests, "")
		case "wdqs.test":
			return jsonResponse(http.StatusOK, wikidataSparqlFixture)
		}
		return jsonResponse(http.StatusNotFound, "")
	})
	client.sparqlURLs = []string{"https://qlever.test/sparql", "https://wdqs.test/sparql"}
	client.attempts = 2

	_, err := client.FetchRelatedTitles(context.Background(),
		MediaItem{ID: "tt9000001", Title: "Example Series B", Type: MediaTypeTV})

	require.NoError(t, err)
	require.Equal(t, 1, calls["qlever.test"], "a rate limit must not be sent again")
	require.Equal(t, 1, calls["wdqs.test"], "the fallback endpoint still answers")
}

// Wikidata files some episodes as series, so IMDb's own kind has the last word.
func TestWikidataRelatedTitlesSkipImdbEpisodes(t *testing.T) {
	const episodesFixture = `{"results":{"bindings":[
  {"relation":{"type":"literal","value":"franchise"},"imdbId":{"type":"literal","value":"tt0982037"},"relatedLabel":{"type":"literal","value":"Stewie Kills Lois and Lois Kills Stewie"},"pubDate":{"type":"literal","value":"+2007-11-04T00:00:00Z"}},
  {"relation":{"type":"literal","value":"spinoff"},"imdbId":{"type":"literal","value":"tt0397306"},"relatedLabel":{"type":"literal","value":"American Dad!"}},
  {"relation":{"type":"literal","value":"franchise"},"imdbId":{"type":"literal","value":"tt0385690"},"relatedLabel":{"type":"literal","value":"Stewie Griffin: The Untold Story"}}
]}}`
	client := stubWikidata(t, func(request *http.Request) *http.Response {
		switch request.URL.Host {
		case "wikidata.test":
			return jsonResponse(http.StatusOK, wikidataSearchFixture)
		case "qlever.test":
			return jsonResponse(http.StatusOK, episodesFixture)
		}
		return jsonResponse(http.StatusNotFound, "")
	})
	client.resolveArtwork = func(_ context.Context, imdbID, _ string) (imdbArtwork, error) {
		artwork := map[string]imdbArtwork{
			"tt0982037": {Title: "Stewie Kills Lois", Kind: "TV episode", Type: imdbResultKindTV, Year: 2007},
			"tt0397306": {Title: "American Dad!", Kind: "TV series", Type: imdbResultKindTV, Year: 2005},
			"tt0385690": {Title: "Stewie Griffin: The Untold Story", Kind: "video", Type: imdbResultKindVideo, Year: 2005},
		}
		return artwork[imdbID], nil
	}

	results, err := client.FetchRelatedTitles(context.Background(),
		MediaItem{ID: "tt0182576", Title: "Family Guy", Type: MediaTypeTV})

	require.NoError(t, err)
	require.Len(t, results, 2)
	for _, result := range results {
		require.NotEqual(t, "tt0982037", result.Id, "an episode is part of the series, not related to it")
	}
}

func TestParseWikidataDateKeepsOnlyARealDay(t *testing.T) {
	require.Equal(t, "2019-10-11", parseWikidataDate("+2019-10-11T00:00:00Z"))
	require.Equal(t, "", parseWikidataDate(""))
	require.Equal(t, "", parseWikidataDate("+2019-00-00T00:00:00Z"))
	require.Equal(t, "", parseWikidataDate("+2019"))
}

func TestWikidataRelatedTitlesTakeKindsFromImdbArtwork(t *testing.T) {
	const kindsFixture = `{"results":{"bindings":[
  {"relation":{"type":"literal","value":"sequel"},"imdbId":{"type":"literal","value":"tt8000001"},"relatedLabel":{"type":"literal","value":"A Game"}},
  {"relation":{"type":"literal","value":"prequel"},"imdbId":{"type":"literal","value":"tt8000002"},"relatedLabel":{"type":"literal","value":"A Short"}},
  {"relation":{"type":"literal","value":"franchise"},"imdbId":{"type":"literal","value":"tt8000003"},"relatedLabel":{"type":"literal","value":"tt8000003"}}
]}}`
	client := stubWikidata(t, func(request *http.Request) *http.Response {
		switch request.URL.Host {
		case "wikidata.test":
			return jsonResponse(http.StatusOK, wikidataSearchFixture)
		case "qlever.test":
			return jsonResponse(http.StatusOK, kindsFixture)
		}
		return jsonResponse(http.StatusNotFound, "")
	})
	client.resolveArtwork = func(_ context.Context, imdbID, _ string) (imdbArtwork, error) {
		artwork := map[string]imdbArtwork{
			"tt8000001": {Title: "IMDb Game Result", Type: imdbResultKindGame, Year: 1997},
			"tt8000002": {Title: "A Short", Type: imdbResultKindShort, Year: 2017},
			"tt8000003": {Title: "Blade Runner: Black Out 2022", Type: imdbResultKindVideo, Year: 2017},
		}
		result := artwork[imdbID]
		result.PosterURL = "https://img.test/" + imdbID + ".jpg"
		return result, nil
	}

	results, err := client.FetchRelatedTitles(context.Background(),
		MediaItem{ID: "tt9000001", Title: "Example Series B", Type: MediaTypeTV})
	require.NoError(t, err)
	require.Len(t, results, 3)
	byID := make(map[string]watchlistapi.RelatedTitle, len(results))
	for _, result := range results {
		byID[result.Id] = result
	}
	require.Equal(t, string(imdbResultKindGame), *byID["tt8000001"].Type)
	require.Equal(t, "A Game", byID["tt8000001"].Title)
	require.Equal(t, 1997, *byID["tt8000001"].Year)
	require.Equal(t, "https://img.test/tt8000001.jpg", *byID["tt8000001"].PosterUrl)
	require.Equal(t, string(imdbResultKindShort), *byID["tt8000002"].Type)
	require.Equal(t, 2017, *byID["tt8000002"].Year)
	require.Equal(t, string(imdbResultKindVideo), *byID["tt8000003"].Type)
	require.Equal(t, 2017, *byID["tt8000003"].Year)
	require.Equal(t, "Blade Runner: Black Out 2022", byID["tt8000003"].Title)
}

func TestWikidataFallsBackToTheSecondSparqlEndpoint(t *testing.T) {
	endpointHits := map[string]int{}
	client := stubWikidata(t, func(request *http.Request) *http.Response {
		endpointHits[request.URL.Host]++
		switch request.URL.Host {
		case "wikidata.test":
			return jsonResponse(http.StatusOK, wikidataSearchFixture)
		case "qlever.test":
			return jsonResponse(http.StatusServiceUnavailable, "overloaded")
		case "wdqs.test":
			return jsonResponse(http.StatusOK, wikidataSparqlFixture)
		}
		return jsonResponse(http.StatusNotFound, "")
	})

	results, err := client.FetchRelatedTitles(context.Background(),
		MediaItem{ID: "tt9000001", Title: "Example Series B", Type: MediaTypeTV})
	require.NoError(t, err)
	require.Len(t, results, 3)
	// A transient endpoint failure is retried once before the fallback runs.
	require.Equal(t, 2, endpointHits["qlever.test"])
	require.Equal(t, 1, endpointHits["wdqs.test"])
}

func TestWikidataUnknownTitleCachesAnEmptyAnswer(t *testing.T) {
	client := stubWikidata(t, func(request *http.Request) *http.Response {
		require.Equal(t, "wikidata.test", request.URL.Host)
		return jsonResponse(http.StatusOK, `{"query":{"search":[]}}`)
	})

	results, err := client.FetchRelatedTitles(context.Background(),
		MediaItem{ID: "tt0000001", Title: "Nothing", Type: MediaTypeMovie})
	require.NoError(t, err)
	require.NotNil(t, results)
	require.Empty(t, results)
}

func TestWikidataRejectsAnUnexpectedEntityId(t *testing.T) {
	client := stubWikidata(t, func(request *http.Request) *http.Response {
		require.Equal(t, "wikidata.test", request.URL.Host)
		return jsonResponse(http.StatusOK, `{"query":{"search":[{"title":"Q1079 } UNION { ?x ?y ?z"}]}}`)
	})

	_, err := client.FetchRelatedTitles(context.Background(),
		MediaItem{ID: "tt9000001", Title: "Example Series B", Type: MediaTypeTV})
	require.Error(t, err)
}

func TestWikidataRejectsNonImdbIds(t *testing.T) {
	client := stubWikidata(t, func(*http.Request) *http.Response {
		t.Fatal("a non-IMDb id must not reach the provider")
		return nil
	})
	_, err := client.FetchRelatedTitles(context.Background(), MediaItem{ID: "igdb:1234"})
	require.Error(t, err)
}
