// AniList queries wrapped in the domain's search, season and airing types.

package watchorder

import (
	"cmp"
	"context"
	"fmt"
	"net/http"
	"strings"
	"time"

	"github.com/Khan/genqlient/graphql"
	"github.com/actions-bot-builder/dotfiles/watchlistd/anilist"
	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
)

var DefaultAniListEndpoint = "https://graphql.anilist.co"

type AniListClient struct {
	endpoint string
	client   graphql.Client
	// airing caches schedules the UI asks for repeatedly: opening the same card
	// twice, or the graph dialog right after the details panel, must not spend
	// another two requests of the AniList budget.
	airing *core.TtlCache[string, *AniListAiringSchedule]
	// recommendations are equally slow to answer and slower to change, so a
	// reopened dialog must not pay for them again.
	recommendations *core.TtlCache[int, []AniListRecommendation]
	// titleIDs caches title -> AniList anime matches, including misses, so the
	// same unresolved title is not searched on every request.
	titleIDs *core.TtlCache[string, *AniListSearchResult]
	// titleLookups and scheduleLookups coalesce concurrent identical requests
	// so two screens opening one anime spend one AniList lookup, not two.
	titleLookups    core.InflightGroup[*AniListSearchResult]
	scheduleLookups core.InflightGroup[*AniListAiringSchedule]
}

func NewAniListClient(endpoint string, client *http.Client) *AniListClient {
	if endpoint == "" {
		endpoint = DefaultAniListEndpoint
	}
	if client == nil {
		// Every production AniList call shares one paced, retrying client.
		client = sharedAniListHTTPClient()
	}
	return &AniListClient{
		endpoint:        endpoint,
		client:          graphql.NewClient(endpoint, client),
		airing:          core.NewTTLCache[string, *AniListAiringSchedule](anilistAiringCacheTTL, anilistAiringCacheMaxEntries, cloneAiringSchedule),
		recommendations: core.NewTTLCache[int, []AniListRecommendation](anilistRecommendationsCacheTTL, anilistRecommendationsCacheMaxEntries, cloneRecommendations),
		titleIDs:        core.NewTTLCache[string, *AniListSearchResult](anilistTitleCacheTTL, anilistTitleCacheMaxEntries, cloneAniListSearchResult),
	}
}

type AniListSearchResult struct {
	ID           uint64   `json:"id"`
	IDMal        uint64   `json:"id_mal,omitempty"`
	SiteURL      string   `json:"site_url,omitempty"`
	TitleRomaji  string   `json:"title_romaji,omitempty"`
	TitleEnglish string   `json:"title_english,omitempty"`
	Synonyms     []string `json:"synonyms,omitempty"`
}

type AniListMediaSearchResult struct {
	ID          string              `json:"id"`
	Format      anilist.MediaFormat `json:"format,omitempty"`
	Title       string              `json:"title"`
	CoverURL    string              `json:"cover_url,omitempty"`
	Description string              `json:"description,omitempty"`
	Status      core.MediaStatus    `json:"status,omitempty"`
	StartDate   string              `json:"start_date,omitempty"`
	Chapters    int                 `json:"chapters,omitempty"`
	Volumes     int                 `json:"volumes,omitempty"`
	Genres      []string            `json:"genres,omitempty"`
}

type AniListRecommendation struct {
	ID            uint64              `json:"id"`
	IDMal         uint64              `json:"id_mal,omitempty"`
	Title         string              `json:"title"`
	TitleRomaji   string              `json:"title_romaji,omitempty"`
	TitleEnglish  string              `json:"title_english,omitempty"`
	CoverImageURL string              `json:"cover_image_url,omitempty"`
	AverageScore  int                 `json:"average_score,omitempty"`
	Rating        int                 `json:"rating,omitempty"`
	Format        anilist.MediaFormat `json:"format,omitempty"`
	SiteURL       string              `json:"site_url,omitempty"`
	Genres        []string            `json:"genres,omitempty"`
}

func (c *AniListClient) SearchAnime(ctx context.Context, search string) ([]AniListSearchResult, error) {
	resp, err := anilist.SearchAnime(ctx, c.client, search)
	if err != nil {
		return nil, fmt.Errorf("anilist search anime: %w", err)
	}
	if resp == nil || resp.Page.Media == nil {
		return nil, nil
	}

	results := make([]AniListSearchResult, 0, len(resp.Page.Media))
	for _, m := range resp.Page.Media {
		results = append(results, AniListSearchResult{
			ID:           uint64(m.Id),
			IDMal:        uint64(m.IdMal),
			SiteURL:      m.SiteUrl,
			TitleRomaji:  m.Title.Romaji,
			TitleEnglish: m.Title.English,
			Synonyms:     m.Synonyms,
		})
	}
	return results, nil
}

// names is every name AniList knows for a search hit. The aliases matter: for
// "Heavenly Delusion" AniList's only official title is "Tengoku Daimakyo", and
// the English name the app stores lives in the synonyms.
func (r AniListSearchResult) Names() []string {
	names := make([]string, 0, 2+len(r.Synonyms))
	names = append(names, r.TitleEnglish, r.TitleRomaji)
	return append(names, r.Synonyms...)
}

func anilistTitleMatches(result AniListSearchResult, title string) bool {
	return AnyTitleMatches(title, result.Names()...)
}

// resolveAnimeByTitle accepts only a result whose title matches the query; no
// match is a per-title miss, while search failures remain errors. Both hits
// and misses are cached, and concurrent lookups for one title share a search.
func (c *AniListClient) ResolveAnimeByTitle(ctx context.Context, title string) (*AniListSearchResult, error) {
	return c.resolveAnimeByTitleCached(ctx, title, true)
}

// resolveAnimeByTitleRevalidating reuses a positive title -> id match but not a
// cached miss. Watch-order lookups carry their own persisted daily stamp, so a
// lookup that is due again must actually reach AniList when the title was not
// matched before.
func (c *AniListClient) resolveAnimeByTitleRevalidating(ctx context.Context, title string) (*AniListSearchResult, error) {
	return c.resolveAnimeByTitleCached(ctx, title, false)
}

func (c *AniListClient) resolveAnimeByTitleCached(ctx context.Context, title string, useCachedMiss bool) (*AniListSearchResult, error) {
	key := core.CleanID(title)
	if key == "" {
		return nil, nil
	}
	cachedUsable := func(value *AniListSearchResult, ok bool) bool {
		return ok && (value != nil || useCachedMiss)
	}
	if cached, ok := c.titleIDs.Get(key); cachedUsable(cached, ok) {
		return cached, nil
	}
	lookupKey := "title:" + key
	if !useCachedMiss {
		lookupKey += ":fresh"
	}
	return c.titleLookups.Do(ctx, lookupKey, func() (*AniListSearchResult, error) {
		if cached, ok := c.titleIDs.Get(key); cachedUsable(cached, ok) {
			return cached, nil
		}
		results, err := c.SearchAnime(ctx, title)
		if err != nil {
			return nil, err
		}
		var match *AniListSearchResult
		for i := range results {
			if anilistTitleMatches(results[i], title) {
				matched := results[i]
				match = &matched
				break
			}
		}
		c.titleIDs.Put(key, match)
		return cloneAniListSearchResult(match), nil
	})
}

const (
	anilistTitleCacheTTL        = 6 * time.Hour
	anilistTitleCacheMaxEntries = 512
)

func cloneAniListSearchResult(result *AniListSearchResult) *AniListSearchResult {
	if result == nil {
		return nil
	}
	cloned := *result
	if result.Synonyms != nil {
		cloned.Synonyms = append([]string(nil), result.Synonyms...)
	}
	return &cloned
}

func (c *AniListClient) SearchReadingMedia(ctx context.Context, search string, lightNovel bool) ([]AniListMediaSearchResult, error) {
	formats := []anilist.MediaFormat{anilist.MediaFormatManga, anilist.MediaFormatOneShot}
	prefix := core.ProviderPrefixAniListManga
	if lightNovel {
		formats = []anilist.MediaFormat{anilist.MediaFormatNovel}
		prefix = core.ProviderPrefixAniListNovel
	}

	resp, err := anilist.SearchReadingMedia(ctx, c.client, search, formats)
	if err != nil {
		return nil, fmt.Errorf("anilist search reading: %w", err)
	}
	if resp == nil || resp.Page.Media == nil {
		return nil, nil
	}

	results := make([]AniListMediaSearchResult, 0, len(resp.Page.Media))
	for _, m := range resp.Page.Media {
		title := m.Title.English
		if strings.TrimSpace(title) == "" {
			title = m.Title.Romaji
		}
		dateStr := formatFuzzyDate(m.StartDate.Year, m.StartDate.Month, m.StartDate.Day)
		status := core.MediaStatus(m.Status)
		switch m.Status {
		case anilist.MediaStatusReleasing:
			status = core.MediaStatusRunning
		case anilist.MediaStatusFinished:
			status = core.MediaStatusEnded
		case anilist.MediaStatusNotYetReleased:
			status = core.MediaStatusUpcoming
		}

		results = append(results, AniListMediaSearchResult{
			ID:          fmt.Sprintf("%s%d", prefix, m.Id),
			Format:      m.Format,
			Title:       title,
			CoverURL:    m.CoverImage.Large,
			Description: core.CleanHTMLSummary(m.Description),
			Status:      status,
			StartDate:   dateStr,
			Chapters:    m.Chapters,
			Volumes:     m.Volumes,
			Genres:      m.Genres,
		})
	}
	return results, nil
}

func (c *AniListClient) FetchRecommendations(ctx context.Context, id int) ([]AniListRecommendation, error) {
	if results, ok := c.cachedRecommendations(id); ok {
		return results, nil
	}
	results, err := c.fetchRecommendations(ctx, id)
	if err != nil {
		return nil, err
	}
	c.storeRecommendations(id, results)
	return results, nil
}

func (c *AniListClient) fetchRecommendations(ctx context.Context, id int) ([]AniListRecommendation, error) {
	resp, err := anilist.AnimeRecommendations(ctx, c.client, id)
	if err != nil {
		return nil, fmt.Errorf("anilist recommendations: %w", err)
	}
	if resp == nil || resp.Media.Recommendations.Nodes == nil {
		return nil, nil
	}

	results := make([]AniListRecommendation, 0, len(resp.Media.Recommendations.Nodes))
	for _, n := range resp.Media.Recommendations.Nodes {
		rec := n.MediaRecommendation
		if rec.Id == 0 {
			continue
		}
		title := rec.Title.English
		if strings.TrimSpace(title) == "" {
			title = rec.Title.Romaji
		}
		results = append(results, AniListRecommendation{
			ID:            uint64(rec.Id),
			IDMal:         uint64(rec.IdMal),
			Title:         title,
			TitleRomaji:   rec.Title.Romaji,
			TitleEnglish:  rec.Title.English,
			CoverImageURL: cmp.Or(rec.CoverImage.Large, rec.CoverImage.Medium),
			AverageScore:  rec.AverageScore,
			Rating:        n.Rating,
			Format:        rec.Format,
			SiteURL:       rec.SiteUrl,
			Genres:        rec.Genres,
		})
	}
	return results, nil
}

const (
	anilistRecommendationsCacheTTL        = 6 * time.Hour
	anilistRecommendationsCacheMaxEntries = 128
)

func (c *AniListClient) cachedRecommendations(id int) ([]AniListRecommendation, bool) {
	return c.recommendations.Get(id)
}

func (c *AniListClient) storeRecommendations(id int, results []AniListRecommendation) {
	c.recommendations.Put(id, results)
}

// cloneRecommendations keeps callers from mutating the cached answer.
func cloneRecommendations(results []AniListRecommendation) []AniListRecommendation {
	cloned := make([]AniListRecommendation, len(results))
	copy(cloned, results)
	for i := range cloned {
		if results[i].Genres != nil {
			cloned[i].Genres = append([]string(nil), results[i].Genres...)
		}
	}
	return cloned
}
