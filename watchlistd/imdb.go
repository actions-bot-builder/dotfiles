// IMDb suggestion and artwork client behind media search.

package watchlist

import (
	"context"
	"encoding/json"
	"fmt"
	"net/http"
	"net/url"
	"strings"
	"time"
	"unicode"
	"unicode/utf8"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"

	"github.com/samber/lo"
)

// Only the daemon queries IMDb's unofficial suggestion endpoint and returns
// poster URLs to clients.
var defaultImdbSuggestionURL = "https://v3.sg.media-imdb.com/suggestion"

// Bounded like the AniList cache: a long-lived daemon sees every typed query.
const imdbCacheMaxEntries = 128

const imdbCacheTTL = 5 * time.Minute

type imdbClient struct {
	baseURL string
	// The suggestion endpoint is cheap to repeat; searches typed by the user
	// arrive faster than the provider's answers, so the cache mainly spares the
	// daemon a burst of identical lookups.
	cache     *ttlCache[string, []watchlistapi.ImdbSearchResult]
	attempts  int
	baseDelay time.Duration
}

func newImdbClient() *imdbClient {
	return &imdbClient{
		baseURL: defaultImdbSuggestionURL,
		cache: newTTLCache[string, []watchlistapi.ImdbSearchResult](imdbCacheTTL, imdbCacheMaxEntries,
			func(results []watchlistapi.ImdbSearchResult) []watchlistapi.ImdbSearchResult {
				return append([]watchlistapi.ImdbSearchResult(nil), results...)
			}),
		attempts:  2,
		baseDelay: 400 * time.Millisecond,
	}
}

func (client *imdbClient) Search(ctx context.Context, query string) ([]watchlistapi.ImdbSearchResult, error) {
	clean := strings.TrimSpace(query)
	if clean == "" {
		return nil, nil
	}
	key := strings.ToLower(clean)
	if results, ok := client.cache.get(key); ok {
		return results, nil
	}
	results, err := client.fetch(ctx, clean)
	if err != nil {
		return nil, err
	}
	client.cache.put(key, results)
	return append([]watchlistapi.ImdbSearchResult(nil), results...), nil
}

type imdbArtwork struct {
	Title     string
	PosterURL string
	Type      imdbResultKind
	// Kind is IMDb's own wording ("TV episode", "TV series", "video game"),
	// which Type collapses into a medium.
	Kind string
	Year int
}

// Artwork resolves poster and type in one suggestion lookup.
func (client *imdbClient) Artwork(ctx context.Context, imdbID, title string) (imdbArtwork, error) {
	cid := cleanID(imdbID)
	cleanTitle := strings.TrimSpace(title)
	if cid == "" && cleanTitle == "" {
		return imdbArtwork{}, nil
	}
	// Resolve by id first because Wikidata labels may be localized.
	queries := make([]string, 0, 2)
	if cid != "" {
		queries = append(queries, cid)
	}
	if cleanTitle != "" {
		queries = append(queries, cleanTitle)
	}
	for _, query := range queries {
		results, err := client.Search(ctx, query)
		if err != nil {
			return imdbArtwork{}, err
		}
		for _, result := range results {
			artwork := imdbArtwork{
				Title:     result.Title,
				Year:      lo.FromPtr(result.Year),
				PosterURL: lo.FromPtr(result.ImageUrl),
				Type:      imdbResultType(result),
				Kind:      strings.TrimSpace(lo.FromPtr(result.Type)),
			}
			if cid == "" {
				if artwork.PosterURL != "" {
					return artwork, nil
				}
				continue
			}
			if strings.EqualFold(result.ImdbId, cid) {
				return artwork, nil
			}
		}
	}
	return imdbArtwork{}, nil
}

// PosterURL matches artwork by IMDb id; without an id, it uses the first title match.
func (client *imdbClient) PosterURL(ctx context.Context, imdbID, title string) (string, error) {
	artwork, err := client.Artwork(ctx, imdbID, title)
	if err != nil {
		return "", err
	}
	return artwork.PosterURL, nil
}

func (client *imdbClient) fetch(ctx context.Context, query string) ([]watchlistapi.ImdbSearchResult, error) {
	first, _ := utf8.DecodeRuneInString(query)
	first = unicode.ToLower(first)
	prefix := "x"
	if unicode.IsLetter(first) || unicode.IsDigit(first) {
		prefix = string(first)
	}
	target := strings.TrimRight(client.baseURL, "/") + "/" + prefix + "/" +
		url.PathEscape(strings.ToLower(query)) + ".json"

	return retryProvider(ctx, client.attempts, client.baseDelay, isTransientProviderError,
		func() ([]watchlistapi.ImdbSearchResult, error) {
			var payload imdbSuggestionPayload
			if err := client.fetchOnce(ctx, target, &payload); err != nil {
				return nil, err
			}
			return payload.results(), nil
		})
}

func (client *imdbClient) fetchOnce(ctx context.Context, target string, out *imdbSuggestionPayload) error {
	request, err := http.NewRequestWithContext(ctx, http.MethodGet, target, nil)
	if err != nil {
		return err
	}
	request.Header.Set("User-Agent", "Mozilla/5.0 (X11; Linux x86_64) mymedia/1.0")
	response, err := httpClient.Do(request)
	if err != nil {
		return err
	}
	defer func() { _ = response.Body.Close() }()
	if response.StatusCode < 200 || response.StatusCode >= 300 {
		return providerStatusError{provider: "imdb", status: response.StatusCode}
	}
	if err := json.NewDecoder(response.Body).Decode(out); err != nil {
		return fmt.Errorf("decode imdb suggestions: %w", err)
	}
	return nil
}

type imdbResultKind string

const (
	imdbResultKindGame  imdbResultKind = "game"
	imdbResultKindShort imdbResultKind = "short"
	imdbResultKindMovie imdbResultKind = "movie"
	imdbResultKindVideo imdbResultKind = "video"
	imdbResultKindTV    imdbResultKind = "tv"
)

// imdbMediaType preserves the short kind when IMDb files it under TV.
func imdbMediaType(qid, mediaType string) imdbResultKind {
	cleanQid := strings.ToLower(strings.TrimSpace(qid))
	normalized := strings.ToLower(strings.TrimSpace(mediaType))
	switch {
	case cleanQid == "videogame" || cleanQid == "game" ||
		normalized == "game" || strings.Contains(normalized, "video game"):
		return imdbResultKindGame
	case cleanQid == "short" || strings.Contains(normalized, "short"):
		return imdbResultKindShort
	case cleanQid == "movie" || cleanQid == "tvmovie" ||
		strings.Contains(normalized, "movie") ||
		strings.Contains(normalized, "feature") ||
		strings.Contains(normalized, "film"):
		return imdbResultKindMovie
	case cleanQid == "video" || strings.HasPrefix(normalized, "video"):
		return imdbResultKindVideo
	case strings.HasPrefix(cleanQid, "tv") ||
		strings.Contains(normalized, "tv") ||
		strings.Contains(normalized, "series"):
		return imdbResultKindTV
	}
	return ""
}

func imdbResultType(result watchlistapi.ImdbSearchResult) imdbResultKind {
	kind := imdbMediaType("", lo.FromPtr(result.Type))
	if kind == "" && lo.FromPtr(result.IsMovie) {
		return imdbResultKindMovie
	}
	return kind
}

// imdbResultIsMovie reports whether an IMDb result is a movie.
func imdbResultIsMovie(qid, mediaType string) bool {
	return imdbMediaType(qid, mediaType) == imdbResultKindMovie
}

// imdbKindIsEpisode reports whether IMDb files the result as an episode, which
// is a part of a series rather than a title of its own.
func imdbKindIsEpisode(kind string) bool {
	return strings.Contains(strings.ToLower(strings.TrimSpace(kind)), "episode")
}

type imdbSuggestionPayload struct {
	Suggestions []struct {
		ID    string `json:"id"`
		Label string `json:"l"`
		Type  string `json:"q"`
		QID   string `json:"qid"`
		Year  int    `json:"y"`
		Cast  string `json:"s"`
		Image *struct {
			ImageURL string `json:"imageUrl"`
		} `json:"i"`
	} `json:"d"`
}

func (payload imdbSuggestionPayload) results() []watchlistapi.ImdbSearchResult {
	results := make([]watchlistapi.ImdbSearchResult, 0, len(payload.Suggestions))
	for _, suggestion := range payload.Suggestions {
		if !strings.HasPrefix(suggestion.ID, providerPrefixIMDb) {
			continue
		}
		mediaType := strings.TrimSpace(suggestion.Type)
		if mediaType == "" {
			mediaType = string(imdbMediaType(suggestion.QID, ""))
		}
		result := watchlistapi.ImdbSearchResult{
			ImdbId:  suggestion.ID,
			Title:   strings.TrimSpace(suggestion.Label),
			Type:    lo.EmptyableToPtr(mediaType),
			Cast:    lo.EmptyableToPtr(strings.TrimSpace(suggestion.Cast)),
			IsMovie: lo.ToPtr(imdbResultIsMovie(suggestion.QID, suggestion.Type)),
		}
		if suggestion.Year > 0 {
			result.Year = lo.ToPtr(suggestion.Year)
		}
		if suggestion.Image != nil {
			result.ImageUrl = lo.EmptyableToPtr(strings.TrimSpace(suggestion.Image.ImageURL))
		}
		results = append(results, result)
	}
	return results
}
