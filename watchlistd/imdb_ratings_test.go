package watchlist

import (
	"net/http"
	"testing"

	"github.com/stretchr/testify/require"
)

func TestLookupIMDbRatingReadsTheLiveTitleSummary(t *testing.T) {
	stubHTTPClient(t, func(request *http.Request) *http.Response {
		require.Equal(t, http.MethodGet, request.Method)
		require.Equal(t, "https://api.graphql.imdb.com/", request.URL.Scheme+"://"+request.URL.Host+"/")
		require.Contains(t, request.URL.Query().Get("query"), `title(id: "tt45368240")`)
		// IMDb's GraphQL parser reads a raw "+" as an operator, not a space, so
		// the transport encoding has to be the percent form.
		require.NotContains(t, request.URL.RawQuery, "+")
		require.Contains(t, request.URL.RawQuery, "%20")
		require.NotEmpty(t, request.Header.Get("x-imdb-client-name"))
		return jsonResponse(http.StatusOK,
			`{"data":{"title":{"ratingsSummary":{"aggregateRating":8.7,"voteCount":83471}}}}`)
	})

	score, err := lookupIMDbRating(t.Context(), "tt45368240")

	require.NoError(t, err)
	require.InDelta(t, 8.7, float64(score.rating), 0.001)
	require.Equal(t, 83471, score.votes)
}

func TestLookupIMDbRatingTreatsAMissingTitleAsAnAnswer(t *testing.T) {
	stubHTTPClient(t, func(*http.Request) *http.Response {
		return jsonResponse(http.StatusOK, `{"data":{"title":null}}`)
	})

	_, err := lookupIMDbRating(t.Context(), "tt0000000")

	require.ErrorIs(t, err, errIMDbTitleMissing)
}

func TestLookupIMDbRatingTreatsNoVotesAsNoScore(t *testing.T) {
	stubHTTPClient(t, func(*http.Request) *http.Response {
		return jsonResponse(http.StatusOK, `{"data":{"title":{"ratingsSummary":null}}}`)
	})

	score, err := lookupIMDbRating(t.Context(), "tt0000000")

	require.NoError(t, err)
	require.Zero(t, score.rating)
	require.Zero(t, score.votes)
}

func TestLookupIMDbRatingSurfacesGraphQLErrors(t *testing.T) {
	stubHTTPClient(t, func(*http.Request) *http.Response {
		return jsonResponse(http.StatusOK,
			`{"errors":[{"message":"Cannot query field ratingsSummary"}]}`)
	})

	_, err := lookupIMDbRating(t.Context(), "tt0000000")

	require.ErrorContains(t, err, "Cannot query field ratingsSummary")
}

func TestLookupIMDbRatingMapsStatusFailuresToProviderErrors(t *testing.T) {
	stubHTTPClient(t, func(*http.Request) *http.Response {
		return jsonResponse(http.StatusServiceUnavailable, `{"errors":[{"message":"busy"}]}`)
	})

	_, err := lookupIMDbRating(t.Context(), "tt0000000")

	var statusErr providerStatusError
	require.ErrorAs(t, err, &statusErr)
	require.Equal(t, http.StatusServiceUnavailable, statusErr.status)
	require.True(t, isTransientProviderError(err))
}
