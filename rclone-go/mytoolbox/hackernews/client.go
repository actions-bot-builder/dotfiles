// Fetches Hacker News front-page story IDs, titles, and points from the public API.

package hackernews

import (
	"context"
	"fmt"
	"log/slog"
	"net/http"
	"strings"
	"sync"
	"time"

	"github.com/actions-bot-builder/dotfiles/libs/go-common/httputil"
)

const (
	defaultAPIBaseURL    = "https://hacker-news.firebaseio.com/v0"
	frontPageSize        = 30
	itemFetchConcurrency = 8
	hackerNewsUserAgent  = "mytoolbox-hackernews"
)

// Story is the minimal front-page item kept in memory: an ID instead of a URL.
type Story struct {
	ID     int
	Title  string
	Points int
	SeenAt time.Time
}

// CommentURL returns the Hacker News comments page for the story ID.
func (s Story) CommentURL() string {
	return fmt.Sprintf("https://news.ycombinator.com/item?id=%d", s.ID)
}

// Client reads the public Hacker News Firebase API.
type Client struct {
	httpClient *http.Client
	apiBaseURL string
}

func NewClient(httpClient *http.Client) *Client {
	if httpClient == nil {
		httpClient = &http.Client{Timeout: 30 * time.Second}
	}
	return &Client{
		httpClient: httpClient,
		apiBaseURL: defaultAPIBaseURL,
	}
}

type itemResponse struct {
	ID      int    `json:"id"`
	Title   string `json:"title"`
	Score   int    `json:"score"`
	Deleted bool   `json:"deleted"`
	Dead    bool   `json:"dead"`
}

// FrontPage fetches the current front page (up to 30 stories) with title and points.
func (c *Client) FrontPage(ctx context.Context) ([]Story, error) {
	base := strings.TrimRight(c.apiBaseURL, "/")
	var ids []int
	if _, err := httputil.GetJSON(ctx, c.httpClient, base+"/topstories.json", &ids,
		httputil.Header("User-Agent", hackerNewsUserAgent),
	); err != nil {
		return nil, fmt.Errorf("fetch top stories: %w", err)
	}
	if len(ids) > frontPageSize {
		ids = ids[:frontPageSize]
	}
	if len(ids) == 0 {
		return nil, nil
	}

	stories := make([]Story, len(ids))
	found := make([]bool, len(ids))
	sem := make(chan struct{}, itemFetchConcurrency)
	var wg sync.WaitGroup
	for index, id := range ids {
		wg.Add(1)
		go func(index, id int) {
			defer wg.Done()
			select {
			case sem <- struct{}{}:
				defer func() { <-sem }()
			case <-ctx.Done():
				return
			}
			story, ok, err := c.fetchItem(ctx, base, id)
			if err != nil {
				if ctx.Err() == nil {
					slog.Warn("Hacker News: failed to fetch item", "id", id, "error", err)
				}
				return
			}
			if !ok {
				return
			}
			stories[index] = story
			found[index] = true
		}(index, id)
	}
	wg.Wait()
	if err := ctx.Err(); err != nil {
		return nil, err
	}

	result := make([]Story, 0, len(ids))
	for index, story := range stories {
		if found[index] {
			result = append(result, story)
		}
	}
	return result, nil
}

func (c *Client) fetchItem(ctx context.Context, base string, id int) (Story, bool, error) {
	itemURL := fmt.Sprintf("%s/item/%d.json", base, id)
	var item itemResponse
	if _, err := httputil.GetJSON(ctx, c.httpClient, itemURL, &item,
		httputil.Header("User-Agent", hackerNewsUserAgent),
	); err != nil {
		return Story{}, false, err
	}
	title := strings.TrimSpace(item.Title)
	if item.Deleted || item.Dead || title == "" {
		return Story{}, false, nil
	}
	return Story{ID: id, Title: title, Points: item.Score}, true, nil
}
