// IMDb title ratings from the public GraphQL endpoint the site itself reads.
//
// OMDb proxies IMDb's score but can lag weeks behind the title page: a 2026
// release still showed the first handful of votes as its final rating while
// IMDb reported the live summary. The GraphQL endpoint is the same source the
// website reads and needs no API key; IMDb asks clients to identify themselves
// with a client-name header.

package catalogue

import (
	"context"
	"errors"
	"fmt"
	"net/http"
	"net/url"
	"strings"

	"github.com/actions-bot-builder/dotfiles/libs/go-common/httputil"
	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
)

var imdbRatingsEndpoint = "https://api.graphql.imdb.com/"

// errIMDbTitleMissing is IMDb saying the id exists in no catalogue entry. That
// is an answer, not a provider failure: the item ratings cache records the miss
// and does not retry until the score expires.
var ErrIMDbTitleMissing = errors.New("IMDb knows no such title")

type ImdbRating struct {
	Rating float32
	Votes  int
}

type imdbRatingsPayload struct {
	Data *struct {
		Title *struct {
			RatingsSummary *struct {
				AggregateRating *float64 `json:"aggregateRating"`
				VoteCount       *int64   `json:"voteCount"`
			} `json:"ratingsSummary"`
		} `json:"title"`
	} `json:"data"`
	Errors []struct {
		Message string `json:"message"`
	} `json:"errors"`
}

// lookupIMDbRating asks IMDb for a title's live summary. A title nobody has
// voted on answers with no score, which the caller stores as an answered miss.
func LookupIMDbRating(ctx context.Context, imdbID string) (ImdbRating, error) {
	id := core.CleanID(imdbID)
	endpoint, err := url.Parse(imdbRatingsEndpoint)
	if err != nil {
		return ImdbRating{}, fmt.Errorf("parse IMDb ratings endpoint: %w", err)
	}
	query := endpoint.Query()
	query.Set("query", fmt.Sprintf(
		`query { title(id: %q) { ratingsSummary { aggregateRating voteCount } } }`, id))
	// url.Values.Encode spaces as "+", which IMDb's GraphQL parser rejects as a
	// literal character instead of treating it as form encoding.
	endpoint.RawQuery = strings.ReplaceAll(query.Encode(), "+", "%20")

	var payload imdbRatingsPayload
	status, err := httputil.GetJSON(ctx, core.HttpClient, endpoint.String(), &payload,
		httputil.Header("x-imdb-client-name", "imdb-web-next-localized"),
		httputil.Header("user-agent", "Mozilla/5.0 (X11; Linux x86_64) mymedia/1.0"))
	if err != nil {
		if status != 0 && (status < http.StatusOK || status >= http.StatusMultipleChoices) {
			return ImdbRating{}, core.ProviderStatusError{Provider: "imdb", Status: status}
		}
		return ImdbRating{}, fmt.Errorf("IMDb rating lookup: %w", err)
	}
	if payload.Data == nil {
		if len(payload.Errors) > 0 && payload.Errors[0].Message != "" {
			return ImdbRating{}, fmt.Errorf("IMDb rating lookup: %s", payload.Errors[0].Message)
		}
		return ImdbRating{}, errors.New("IMDb rating lookup: response carried no data")
	}
	if payload.Data.Title == nil {
		return ImdbRating{}, ErrIMDbTitleMissing
	}
	summary := payload.Data.Title.RatingsSummary
	if summary == nil || summary.AggregateRating == nil || *summary.AggregateRating <= 0 {
		return ImdbRating{}, nil
	}
	score := ImdbRating{Rating: float32(*summary.AggregateRating)}
	if summary.VoteCount != nil && *summary.VoteCount > 0 {
		score.Votes = int(*summary.VoteCount)
	}
	return score, nil
}
