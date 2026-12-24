package watchlist

import (
	"net/http"
	"testing"

	catalogue "github.com/actions-bot-builder/dotfiles/watchlistd/catalogue"
	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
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

	score, err := catalogue.LookupIMDbRating(t.Context(), "tt45368240")

	require.NoError(t, err)
	require.InDelta(t, 8.7, float64(score.Rating), 0.001)
	require.Equal(t, 83471, score.Votes)
}

func TestLookupIMDbRatingTreatsAMissingTitleAsAnAnswer(t *testing.T) {
	stubHTTPClient(t, func(*http.Request) *http.Response {
		return jsonResponse(http.StatusOK, `{"data":{"title":null}}`)
	})

	_, err := catalogue.LookupIMDbRating(t.Context(), "tt0000000")

	require.ErrorIs(t, err, catalogue.ErrIMDbTitleMissing)
}

func TestLookupIMDbRatingTreatsNoVotesAsNoScore(t *testing.T) {
	stubHTTPClient(t, func(*http.Request) *http.Response {
		return jsonResponse(http.StatusOK, `{"data":{"title":{"ratingsSummary":null}}}`)
	})

	score, err := catalogue.LookupIMDbRating(t.Context(), "tt0000000")

	require.NoError(t, err)
	require.Zero(t, score.Rating)
	require.Zero(t, score.Votes)
}

func TestLookupIMDbRatingSurfacesGraphQLErrors(t *testing.T) {
	stubHTTPClient(t, func(*http.Request) *http.Response {
		return jsonResponse(http.StatusOK,
			`{"errors":[{"message":"Cannot query field ratingsSummary"}]}`)
	})

	_, err := catalogue.LookupIMDbRating(t.Context(), "tt0000000")

	require.ErrorContains(t, err, "Cannot query field ratingsSummary")
}

func TestLookupIMDbRatingMapsStatusFailuresToProviderErrors(t *testing.T) {
	stubHTTPClient(t, func(*http.Request) *http.Response {
		return jsonResponse(http.StatusServiceUnavailable, `{"errors":[{"message":"busy"}]}`)
	})

	_, err := catalogue.LookupIMDbRating(t.Context(), "tt0000000")

	var statusErr core.ProviderStatusError
	require.ErrorAs(t, err, &statusErr)
	require.Equal(t, http.StatusServiceUnavailable, statusErr.Status)
	require.True(t, core.IsTransientProviderError(err))
}
