// TVMaze client: show lookup and show details.

package watchlist

import (
	"context"
	"fmt"
	"net/http"

	"github.com/actions-bot-builder/dotfiles/libs/go-common/httputil"
)

type TVMazeClient struct {
	HTTPClient *http.Client
	BaseURL    string
}

func NewTVMazeClient(client *http.Client) *TVMazeClient {
	if client == nil {
		client = httpClient
	}
	return &TVMazeClient{
		HTTPClient: client,
		BaseURL:    "https://api.tvmaze.com",
	}
}

func (c *TVMazeClient) getShow(ctx context.Context, endpoint, opName string) (*TvmazeShow, int, error) {
	var data TvmazeShow
	status, err := httputil.GetJSON(ctx, c.HTTPClient, c.BaseURL+endpoint, &data)
	if err != nil {
		return nil, status, fmt.Errorf("%s: %w", opName, err)
	}
	return &data, status, nil
}

func (c *TVMazeClient) LookupShow(ctx context.Context, imdbID string) (*TvmazeShow, int, error) {
	return c.getShow(ctx, "/lookup/shows?imdb="+imdbID, "lookup")
}

func (c *TVMazeClient) GetShowDetails(ctx context.Context, tvmazeID uint64) (*TvmazeShow, int, error) {
	return c.getShow(ctx, fmt.Sprintf("/shows/%d?embed[]=seasons&embed[]=previousepisode", tvmazeID), "details")
}
