// Fetches Hacker News top-story IDs and story metadata from the public API.

package hackernews

import (
	"context"
	"fmt"
	"log/slog"
	"net/http"
	"strings"
	"sync"
	"sync/atomic"
	"time"

	"github.com/actions-bot-builder/dotfiles/libs/go-common/httputil"
)

const (
	defaultAPIBaseURL    = "https://hacker-news.firebaseio.com/v0"
	itemFetchConcurrency = 8
	hackerNewsUserAgent  = "mytoolbox-hackernews"
)

// Story is a top-list item with its occurrence count and transient metadata.
// URL is retained only for source compatibility; links in the digest always
// point to the Hacker News comments page and URLs are never persisted.
type Story struct {
	ID      int
	Title   string
	URL     string
	Count   int
	SeenAt  time.Time
	PubDate time.Time
}

// CommentURL returns the Hacker News comments page for the story ID.
func (s Story) CommentURL() string {
	return fmt.Sprintf("https://news.ycombinator.com/item?id=%d", s.ID)
}

// LinkURL returns the Hacker News comments page for the story ID.
func (s Story) LinkURL() string {
	return s.CommentURL()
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
	URL     string `json:"url"`
	Time    int64  `json:"time"`
	PubDate string `json:"pubDate"`
	Deleted bool   `json:"deleted"`
	Dead    bool   `json:"dead"`
}

func parseItemPubDate(item itemResponse) time.Time {
	if raw := strings.TrimSpace(item.PubDate); raw != "" {
		for _, layout := range []string{
			time.RFC1123Z,
			time.RFC1123,
			time.RFC822Z,
			time.RFC822,
			time.RFC3339,
			"Mon, 2 Jan 2006 15:04:05 -0700",
		} {
			if parsed, err := time.Parse(layout, raw); err == nil {
				return parsed.UTC()
			}
		}
	}
	if item.Time > 0 {
		return time.Unix(item.Time, 0).UTC()
	}
	return time.Time{}
}

// TopStoryIDs fetches the current ordered list of top-story IDs.
func (c *Client) TopStoryIDs(ctx context.Context) ([]int, error) {
	base := strings.TrimRight(c.apiBaseURL, "/")
	var ids []int
	if _, err := httputil.GetJSON(ctx, c.httpClient, base+"/topstories.json", &ids,
		httputil.Header("User-Agent", hackerNewsUserAgent),
	); err != nil {
		return nil, fmt.Errorf("fetch top stories: %w", err)
	}
	return ids, nil
}

// Details fetches metadata for the requested story IDs. Unavailable, deleted,
// dead, and blank-title items are skipped; per-item failures are logged.
func (c *Client) Details(ctx context.Context, ids []int) ([]Story, error) {
	if len(ids) == 0 {
		return nil, nil
	}
	base := strings.TrimRight(c.apiBaseURL, "/")

	stories := make([]Story, len(ids))
	found := make([]bool, len(ids))
	var failed atomic.Int32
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
				failed.Add(1)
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
	if len(result) == 0 && failed.Load() > 0 {
		return nil, fmt.Errorf("fetch story details: %d of %d requests failed", failed.Load(), len(ids))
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
	return Story{ID: id, Title: title, PubDate: parseItemPubDate(item)}, true, nil
}
