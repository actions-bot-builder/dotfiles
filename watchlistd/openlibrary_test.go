package watchlist

import (
	"context"
	"net/http"
	"testing"

	catalogue "github.com/actions-bot-builder/dotfiles/watchlistd/catalogue"
	"github.com/stretchr/testify/require"
)

// The Qt app used to parse this payload itself; the mapping lives here now.
const openLibraryPayload = `{
  "docs": [
    {
      "key": "/works/OL893415W",
      "title": "Example Novel C",
      "author_name": ["Example Author A", "Brian Herbert"],
      "first_publish_year": 1965,
      "number_of_pages_median": 412,
      "cover_i": 12345
    },
    {"key": "/works/OL17076470W", "title": "Example Book"},
    {"key": "/works/OL9W", "title": "   "}
  ]
}`

func stubOpenLibrary(t *testing.T, handler func(*http.Request) *http.Response) *catalogue.OpenLibraryClient {
	t.Helper()
	client := catalogue.NewOpenLibraryClient()
	// Tests must not wait out the production retry pacing.
	client.BaseDelay = 0
	client.Http = &http.Client{Transport: roundTripFunc(handler)}
	return client
}

func TestOpenLibrarySearchMapsResults(t *testing.T) {
	var gotURL string
	client := stubOpenLibrary(t, func(request *http.Request) *http.Response {
		gotURL = request.URL.String()
		return jsonResponse(http.StatusOK, openLibraryPayload)
	})

	results, err := client.SearchBooks(context.Background(), "  sample  ", 10)
	require.NoError(t, err)

	require.Contains(t, gotURL, "q=sample")
	require.Contains(t, gotURL, "limit=10")
	require.Contains(t, gotURL, "fields=")
	require.Contains(t, gotURL, "cover_i")

	// The blank-titled document is dropped rather than shown as an empty row.
	require.Len(t, results, 2)
	require.Equal(t, "ol:OL893415W", results[0].Id)
	require.Equal(t, "Example Novel C", results[0].Title)
	require.Equal(t, "Example Author A", *results[0].Author)
	require.Equal(t, 1965, *results[0].FirstPublishYear)
	require.Equal(t, 412, *results[0].PageCount)
	require.Equal(t, "https://covers.openlibrary.org/b/id/12345-L.jpg", *results[0].CoverUrl)
	require.Equal(t, "ol:OL17076470W", results[1].Id)
	require.Nil(t, results[1].CoverUrl)
	require.Nil(t, results[1].Author)
}

func TestOpenLibrarySearchSkipsBlankQuery(t *testing.T) {
	calls := 0
	client := stubOpenLibrary(t, func(*http.Request) *http.Response {
		calls++
		return jsonResponse(http.StatusOK, openLibraryPayload)
	})

	results, err := client.SearchBooks(context.Background(), "   ", 10)
	require.NoError(t, err)
	require.Empty(t, results)
	require.Zero(t, calls)
}

func TestOpenLibrarySearchRetriesTransientFailures(t *testing.T) {
	calls := 0
	client := stubOpenLibrary(t, func(*http.Request) *http.Response {
		calls++
		if calls == 1 {
			return jsonResponse(http.StatusServiceUnavailable, `{"message":"slow down"}`)
		}
		return jsonResponse(http.StatusOK, `{"docs":[{"key":"/works/OL9W","title":"Example Novel C"}]}`)
	})

	results, err := client.SearchBooks(context.Background(), "sample", 10)
	require.NoError(t, err)
	require.Equal(t, 2, calls)
	require.Len(t, results, 1)
	require.Equal(t, "ol:OL9W", results[0].Id)
}

func TestOpenLibrarySearchStopsOnRejectedQuery(t *testing.T) {
	calls := 0
	client := stubOpenLibrary(t, func(*http.Request) *http.Response {
		calls++
		return jsonResponse(http.StatusBadRequest, `{"message":"bad query"}`)
	})

	_, err := client.SearchBooks(context.Background(), "sample", 10)
	require.Error(t, err)
	// A 4xx the catalogue meant is not worth three attempts.
	require.Equal(t, 1, calls)
	require.False(t, catalogue.IsTransientOpenLibraryError(err))
}

func TestOpenLibrarySearchGivesUpAfterItsAttempts(t *testing.T) {
	calls := 0
	client := stubOpenLibrary(t, func(*http.Request) *http.Response {
		calls++
		return jsonResponse(http.StatusBadGateway, `{"message":"down"}`)
	})

	_, err := client.SearchBooks(context.Background(), "sample", 10)
	require.Error(t, err)
	require.Equal(t, client.Attempts, calls)
	require.True(t, catalogue.IsTransientOpenLibraryError(err))
}

func TestOpenLibrarySearchReportsMalformedReplies(t *testing.T) {
	calls := 0
	client := stubOpenLibrary(t, func(*http.Request) *http.Response {
		calls++
		return jsonResponse(http.StatusOK, "not json")
	})

	_, err := client.SearchBooks(context.Background(), "sample", 10)
	require.ErrorContains(t, err, "decode openlibrary search")
	// A truncated body is as transient as a 5xx, so the query is retried before
	// the reason reaches the user.
	require.Equal(t, client.Attempts, calls)
}
