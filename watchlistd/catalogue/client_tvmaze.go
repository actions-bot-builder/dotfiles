// TVMaze client: show lookup and show details.

package catalogue

import (
	"context"
	"fmt"
	"net/http"

	"github.com/actions-bot-builder/dotfiles/libs/go-common/httputil"
	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
)

type TVMazeClient struct {
	HTTPClient *http.Client
	BaseURL    string
}

func NewTVMazeClient(client *http.Client) *TVMazeClient {
	if client == nil {
		client = core.HttpClient
	}
	return &TVMazeClient{
		HTTPClient: client,
		BaseURL:    "https://api.tvmaze.com",
	}
}

func (c *TVMazeClient) getShow(ctx context.Context, endpoint, opName string) (*core.TvmazeShow, int, error) {
	var data core.TvmazeShow
	status, err := httputil.GetJSON(ctx, c.HTTPClient, c.BaseURL+endpoint, &data)
	if err != nil {
		return nil, status, fmt.Errorf("%s: %w", opName, err)
	}
	return &data, status, nil
}

func (c *TVMazeClient) LookupShow(ctx context.Context, imdbID string) (*core.TvmazeShow, int, error) {
	return c.getShow(ctx, "/lookup/shows?imdb="+imdbID, "lookup")
}

func (c *TVMazeClient) GetShowDetails(ctx context.Context, tvmazeID uint64) (*core.TvmazeShow, int, error) {
	return c.getShow(ctx, fmt.Sprintf("/shows/%d?embed[]=seasons&embed[]=previousepisode", tvmazeID), "details")
}
