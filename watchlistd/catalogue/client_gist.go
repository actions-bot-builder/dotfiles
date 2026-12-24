// Minimal GitHub gist client for the calendar document.

package catalogue

import (
	"bytes"
	"context"
	"fmt"
	"net/http"

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
)

type GistClient struct {
	HTTPClient *http.Client
	BaseURL    string
	GistID     string
}

func NewGistClient(client *http.Client, gistID string) *GistClient {
	if client == nil {
		client = core.HttpClient
	}
	return &GistClient{
		HTTPClient: client,
		BaseURL:    "https://api.github.com/gists",
		GistID:     gistID,
	}
}

func (c *GistClient) GetGist(ctx context.Context, token string) (*http.Response, error) {
	url := fmt.Sprintf("%s/%s", c.BaseURL, c.GistID)
	req, err := http.NewRequestWithContext(ctx, http.MethodGet, url, nil)
	if err != nil {
		return nil, err
	}
	setGitHubHeaders(req, token)
	return c.HTTPClient.Do(req)
}

func (c *GistClient) PatchGist(ctx context.Context, token string, body []byte, ifMatchETag string) (*http.Response, error) {
	url := fmt.Sprintf("%s/%s", c.BaseURL, c.GistID)
	req, err := http.NewRequestWithContext(ctx, http.MethodPatch, url, bytes.NewReader(body))
	if err != nil {
		return nil, err
	}
	setGitHubHeaders(req, token)
	req.Header.Set("Content-Type", "application/json")
	if ifMatchETag != "" {
		req.Header.Set("If-Match", ifMatchETag)
	}
	return c.HTTPClient.Do(req)
}
