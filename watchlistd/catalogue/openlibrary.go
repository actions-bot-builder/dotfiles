// OpenLibrary book search client.

package catalogue

import (
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"net/http"
	"net/url"
	"strconv"
	"strings"
	"time"

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
	"github.com/samber/lo"
)

var (
	DefaultOpenLibrarySearchURL = "https://openlibrary.org/search.json"
	defaultOpenLibraryCoversURL = "https://covers.openlibrary.org"
)

// Only the fields the result rows show.
const openLibrarySearchFields = "key,title,author_name,first_publish_year,cover_i,number_of_pages_median"

type OpenLibraryClient struct {
	searchURL string
	coversURL string
	Http      *http.Client
	// Retry pacing; tests lower it.
	Attempts  int
	BaseDelay time.Duration
}

func NewOpenLibraryClient() *OpenLibraryClient {
	return &OpenLibraryClient{
		searchURL: DefaultOpenLibrarySearchURL,
		coversURL: defaultOpenLibraryCoversURL,
		Http:      &http.Client{Timeout: 20 * time.Second},
		Attempts:  3,
		BaseDelay: 750 * time.Millisecond,
	}
}

// SearchBooks retries transient failures; a query the catalogue rejects or a
// malformed reply fails at once.
func (client *OpenLibraryClient) SearchBooks(ctx context.Context, query string, limit int) ([]watchlistapi.BookSearchResult, error) {
	q := strings.TrimSpace(query)
	if q == "" {
		return nil, nil
	}
	return core.RetryProvider(ctx, client.Attempts, client.BaseDelay, IsTransientOpenLibraryError,
		func() ([]watchlistapi.BookSearchResult, error) {
			return client.searchOnce(ctx, q, limit)
		})
}

func (client *OpenLibraryClient) searchOnce(ctx context.Context, query string, limit int) ([]watchlistapi.BookSearchResult, error) {
	params := url.Values{}
	params.Set("q", query)
	params.Set("limit", strconv.Itoa(limit))
	params.Set("fields", openLibrarySearchFields)
	request, err := http.NewRequestWithContext(ctx, http.MethodGet, client.searchURL+"?"+params.Encode(), nil)
	if err != nil {
		return nil, err
	}
	request.Header.Set("User-Agent", "mymedia/2.0 (https://github.com/actions-bot-builder/dotfiles)")
	response, err := client.Http.Do(request)
	if err != nil {
		return nil, err
	}
	defer func() { _ = response.Body.Close() }()
	if response.StatusCode < 200 || response.StatusCode >= 300 {
		return nil, openLibraryStatusError{status: response.StatusCode}
	}
	var payload openLibrarySearchPayload
	if err := json.NewDecoder(response.Body).Decode(&payload); err != nil {
		return nil, fmt.Errorf("decode openlibrary search: %w", err)
	}
	return payload.results(client.coversURL), nil
}

type openLibraryStatusError struct{ status int }

func (e openLibraryStatusError) Error() string {
	return fmt.Sprintf("openlibrary returned HTTP %d", e.status)
}

// No status at all means DNS, refused or a timeout: worth retrying. A 4xx the
// catalogue meant (bad query, gone) is not.
func IsTransientOpenLibraryError(err error) bool {
	var statusErr openLibraryStatusError
	if errors.As(err, &statusErr) {
		return core.IsRetryableProviderStatus(statusErr.status)
	}
	return true
}

type openLibrarySearchPayload struct {
	Docs []struct {
		Key              string   `json:"key"`
		Title            string   `json:"title"`
		AuthorName       []string `json:"author_name"`
		FirstPublishYear int      `json:"first_publish_year"`
		PageCountMedian  int      `json:"number_of_pages_median"`
		CoverID          int64    `json:"cover_i"`
	} `json:"docs"`
}

func (payload openLibrarySearchPayload) results(coversURL string) []watchlistapi.BookSearchResult {
	results := make([]watchlistapi.BookSearchResult, 0, len(payload.Docs))
	for _, doc := range payload.Docs {
		key := strings.TrimPrefix(strings.TrimPrefix(doc.Key, "/works/"), "/books/")
		title := strings.TrimSpace(doc.Title)
		if key == "" || title == "" {
			continue
		}
		result := watchlistapi.BookSearchResult{Id: core.ProviderPrefixOpenLibrary + key, Title: title}
		if len(doc.AuthorName) > 0 {
			result.Author = lo.ToPtr(doc.AuthorName[0])
		}
		if doc.FirstPublishYear > 0 {
			result.FirstPublishYear = lo.ToPtr(doc.FirstPublishYear)
		}
		if doc.PageCountMedian > 0 {
			result.PageCount = lo.ToPtr(doc.PageCountMedian)
		}
		if doc.CoverID > 0 {
			result.CoverUrl = lo.ToPtr(fmt.Sprintf("%s/b/id/%d-L.jpg", strings.TrimRight(coversURL, "/"), doc.CoverID))
		}
		results = append(results, result)
	}
	return results
}
