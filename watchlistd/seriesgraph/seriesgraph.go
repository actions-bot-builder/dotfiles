// SeriesGraph client: search, detail and season ratings.

package seriesgraph

import (
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"log/slog"
	"net/http"
	"net/url"
	"regexp"
	"sort"
	"strings"
	"time"

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	watchorder "github.com/actions-bot-builder/dotfiles/watchlistd/watchorder"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
	"github.com/samber/lo"
)

var (
	defaultSeriesGraphAPIURL    = "https://seriesgraph.com/api"
	defaultSeriesGraphPosterURL = "https://image.tmdb.org/t/p/w185"
)

var ErrSeriesGraphNotFound = errors.New("no matching series on SeriesGraph")

// Titles carry the year or a parenthesised tag the provider does not index.
var seriesGraphBracketTag = regexp.MustCompile(`\[[^\]]*\]`)

type SeriesGraphClient struct {
	ApiURL    string
	posterURL string
	// Retry pacing; tests lower it.
	attempts  int
	BaseDelay time.Duration
	// searches caches normalized search-term -> provider results, including
	// empty results, so reopening a show does not repeat the title search.
	searches *core.TtlCache[string, []watchlistapi.SeriesGraphSearchResult]
}

const (
	seriesGraphSearchCacheTTL        = 6 * time.Hour
	seriesGraphSearchCacheMaxEntries = 256
)

func NewSeriesGraphClient() *SeriesGraphClient {
	return &SeriesGraphClient{
		ApiURL:    defaultSeriesGraphAPIURL,
		posterURL: defaultSeriesGraphPosterURL,
		attempts:  3,
		BaseDelay: 750 * time.Millisecond,
		searches: core.NewTTLCache[string, []watchlistapi.SeriesGraphSearchResult](
			seriesGraphSearchCacheTTL, seriesGraphSearchCacheMaxEntries,
			cloneSeriesGraphSearchResults),
	}
}

// SearchShows answers the alternate-title popover and the resolution walk.
func (client *SeriesGraphClient) SearchShows(ctx context.Context, searchTerm string) ([]watchlistapi.SeriesGraphSearchResult, error) {
	term := seriesGraphSearchTerm(searchTerm)
	if term == "" {
		return nil, nil
	}
	cacheKey := strings.ToLower(term)
	if cached, ok := client.searches.Get(cacheKey); ok {
		return cloneSeriesGraphSearchResults(cached), nil
	}
	var payload seriesGraphSearchPayload
	if err := client.Get(ctx, "shows/search", url.Values{"searchTerm": {term}}, &payload); err != nil {
		return nil, err
	}
	results := make([]watchlistapi.SeriesGraphSearchResult, 0, len(payload.Results))
	for _, hit := range payload.Results {
		name := strings.TrimSpace(hit.Name)
		if hit.ID <= 0 || name == "" {
			continue
		}
		result := watchlistapi.SeriesGraphSearchResult{Id: hit.ID, Name: name}
		result.OriginalName = lo.EmptyableToPtr(strings.TrimSpace(hit.OriginalName))
		result.FirstAirDate = lo.EmptyableToPtr(strings.TrimSpace(hit.FirstAirDate))
		result.Overview = lo.EmptyableToPtr(strings.TrimSpace(hit.Overview))
		if hit.Popularity > 0 {
			result.Popularity = lo.ToPtr(float32(hit.Popularity))
		}
		if poster := strings.TrimSpace(hit.PosterPath); poster != "" {
			result.PosterUrl = lo.ToPtr(strings.TrimRight(client.posterURL, "/") + "/" +
				strings.TrimLeft(poster, "/"))
		}
		results = append(results, result)
	}
	client.searches.Put(cacheKey, results)
	return cloneSeriesGraphSearchResults(results), nil
}

func cloneSeriesGraphSearchResults(results []watchlistapi.SeriesGraphSearchResult) []watchlistapi.SeriesGraphSearchResult {
	if results == nil {
		return nil
	}
	cloned := make([]watchlistapi.SeriesGraphSearchResult, len(results))
	for i := range results {
		cloned[i] = results[i]
		if results[i].OriginalName != nil {
			value := *results[i].OriginalName
			cloned[i].OriginalName = &value
		}
		if results[i].FirstAirDate != nil {
			value := *results[i].FirstAirDate
			cloned[i].FirstAirDate = &value
		}
		if results[i].Overview != nil {
			value := *results[i].Overview
			cloned[i].Overview = &value
		}
		if results[i].Popularity != nil {
			value := *results[i].Popularity
			cloned[i].Popularity = &value
		}
		if results[i].PosterUrl != nil {
			value := *results[i].PosterUrl
			cloned[i].PosterUrl = &value
		}
	}
	return cloned
}

func (client *SeriesGraphClient) ShowDetail(ctx context.Context, showID int64) (watchlistapi.SeriesGraphShow, error) {
	var payload seriesGraphShowPayload
	if err := client.Get(ctx, fmt.Sprintf("shows/%d", showID), nil, &payload); err != nil {
		return watchlistapi.SeriesGraphShow{}, err
	}
	return seriesGraphShowFromPayload(payload, showID), nil
}

func (client *SeriesGraphClient) SeasonRatings(ctx context.Context, showID int64) ([]watchlistapi.SeriesGraphSeason, error) {
	var payload []seriesGraphSeasonPayload
	if err := client.Get(ctx, fmt.Sprintf("shows/%d/season-ratings", showID), nil, &payload); err != nil {
		return nil, err
	}
	return seriesGraphSeasonsFromPayload(payload), nil
}

// Resolve picks the show an item plots: an explicit override wins, then the
// most popular title match, then -- when the item has an IMDb id -- the first
// title match whose detail carries that id. Without a verified match the most
// popular title hit is still returned, flagged as unmatched, so the view can
// say so instead of showing nothing.
func (client *SeriesGraphClient) Resolve(ctx context.Context, title, imdbID string, overrideShowID int64) (watchlistapi.SeriesGraphShow, error) {
	query := strings.TrimSpace(title)
	imdbID = strings.TrimSpace(imdbID)

	if overrideShowID > 0 {
		overrideStart := time.Now()
		show, err := client.ShowDetail(ctx, overrideShowID)
		slog.Debug("Watchlist: SeriesGraph resolve phases", "title", query,
			"seriesgraph_search_ms", int64(0),
			"imdb_verify_ms", time.Since(overrideStart).Milliseconds())
		if err != nil {
			return watchlistapi.SeriesGraphShow{}, err
		}
		show.Id = overrideShowID
		if strings.TrimSpace(show.Name) == "" {
			show.Name = query
		}
		show.ExpectedImdbId = lo.EmptyableToPtr(imdbID)
		show.ImdbMatched = lo.ToPtr(seriesGraphImdbMatched(show.ImdbId, imdbID))
		return show, nil
	}

	searchStart := time.Now()
	results, err := client.SearchShows(ctx, query)
	searchMs := time.Since(searchStart).Milliseconds()
	if err != nil {
		slog.Debug("Watchlist: SeriesGraph resolve phases", "title", query,
			"seriesgraph_search_ms", searchMs, "imdb_verify_ms", int64(0))
		return watchlistapi.SeriesGraphShow{}, err
	}
	matchID := findBestSeriesGraphMatch(results, query)
	if matchID <= 0 {
		slog.Debug("Watchlist: SeriesGraph resolve phases", "title", query,
			"seriesgraph_search_ms", searchMs, "imdb_verify_ms", int64(0))
		return watchlistapi.SeriesGraphShow{}, ErrSeriesGraphNotFound
	}
	var fallback *watchlistapi.SeriesGraphSearchResult
	for i := range results {
		if results[i].Id == matchID {
			fallback = &results[i]
			break
		}
	}
	if fallback == nil {
		slog.Debug("Watchlist: SeriesGraph resolve phases", "title", query,
			"seriesgraph_search_ms", searchMs, "imdb_verify_ms", int64(0))
		return watchlistapi.SeriesGraphShow{}, ErrSeriesGraphNotFound
	}

	if imdbID == "" {
		slog.Debug("Watchlist: SeriesGraph resolve phases", "title", query,
			"seriesgraph_search_ms", searchMs, "imdb_verify_ms", int64(0))
		return seriesGraphShowFromSearch(*fallback), nil
	}

	verifyStart := time.Now()
	logVerify := func() {
		slog.Debug("Watchlist: SeriesGraph resolve phases", "title", query,
			"seriesgraph_search_ms", searchMs,
			"imdb_verify_ms", time.Since(verifyStart).Milliseconds())
	}
	for _, candidate := range seriesGraphVerificationCandidates(results, query, matchID) {
		detail, detailErr := client.ShowDetail(ctx, candidate.Id)
		if detailErr != nil {
			// A transient failure aborts the walk (the caller may retry); a
			// provider refusal for one candidate only disqualifies it.
			if core.IsTransientProviderError(detailErr) {
				logVerify()
				return watchlistapi.SeriesGraphShow{}, detailErr
			}
			continue
		}
		show := seriesGraphShowFromSearch(candidate)
		show.Id = candidate.Id
		if name := strings.TrimSpace(detail.Name); name != "" {
			show.Name = name
		}
		if year := lo.FromPtr(detail.Year); year != "" {
			show.Year = detail.Year
		}
		if detail.ImdbId != nil && *detail.ImdbId != "" {
			show.ImdbId = detail.ImdbId
		}
		if synopsis := strings.TrimSpace(lo.FromPtr(show.Synopsis)); synopsis == "" {
			show.Synopsis = detail.Synopsis
		}
		show.ExpectedImdbId = lo.EmptyableToPtr(imdbID)
		show.ImdbMatched = lo.ToPtr(seriesGraphImdbMatched(show.ImdbId, imdbID))
		if *show.ImdbMatched {
			logVerify()
			return show, nil
		}
	}
	logVerify()

	unmatched := seriesGraphShowFromSearch(*fallback)
	unmatched.ExpectedImdbId = lo.EmptyableToPtr(imdbID)
	unmatched.ImdbMatched = lo.ToPtr(false)
	return unmatched, nil
}

// seriesGraphStartSeason is the season the graph opens at: the one after the
// last finished one, except that a finished run opens at season 1.
func SeriesGraphStartSeason(watchedSeasons, totalSeasons int) int {
	if watchedSeasons > 0 && watchedSeasons < totalSeasons {
		return watchedSeasons + 1
	}
	return 1
}

// mergeUpcomingEpisodes fills the gaps the provider does not know about yet
// (AniList announces episodes before IMDb indexes them) in the last season.
func MergeUpcomingEpisodes(seasons []watchlistapi.SeriesGraphSeason, upcoming []watchorder.AniListAiringEpisode) []watchlistapi.SeriesGraphSeason {
	if len(seasons) == 0 || len(upcoming) == 0 {
		return seasons
	}
	last := &seasons[len(seasons)-1]
	known := make(map[int]bool, len(last.Episodes))
	for _, episode := range last.Episodes {
		known[episode.EpisodeNumber] = true
	}
	added := false
	for _, airing := range upcoming {
		if airing.Episode <= 0 || known[airing.Episode] {
			continue
		}
		last.Episodes = append(last.Episodes, watchlistapi.SeriesGraphEpisode{
			SeasonNumber:  last.SeasonNumber,
			EpisodeNumber: airing.Episode,
			AirDate:       lo.ToPtr(time.Unix(airing.AiringAt, 0).UTC().Format(time.DateOnly)),
			Announced:     lo.ToPtr(true),
		})
		known[airing.Episode] = true
		added = true
	}
	if !added {
		return seasons
	}
	sort.SliceStable(last.Episodes, func(i, j int) bool {
		return last.Episodes[i].EpisodeNumber < last.Episodes[j].EpisodeNumber
	})
	return seasons
}

func seriesGraphSearchTerm(title string) string {
	return strings.TrimSpace(seriesGraphBracketTag.ReplaceAllString(title, ""))
}

func seriesGraphImdbMatched(imdbID *string, expected string) bool {
	return expected != "" && strings.EqualFold(strings.TrimSpace(lo.FromPtr(imdbID)), expected)
}

func seriesGraphTitleMatches(result watchlistapi.SeriesGraphSearchResult, title string) bool {
	return watchorder.AnyTitleMatches(strings.TrimSpace(title), result.Name, lo.FromPtr(result.OriginalName))
}

func findBestSeriesGraphMatch(results []watchlistapi.SeriesGraphSearchResult, title string) int64 {
	bestID := int64(0)
	bestPopularity := -1.0
	for _, result := range results {
		if !seriesGraphTitleMatches(result, title) {
			continue
		}
		popularity := float64(lo.FromPtr(result.Popularity))
		if popularity > bestPopularity {
			bestPopularity = popularity
			bestID = result.Id
		}
	}
	return bestID
}

// seriesGraphVerificationCandidates is the deduplicated set of title matches,
// best match first. The queue stays bounded: a generic title can match dozens
// of shows, and each check is a provider round trip.
func seriesGraphVerificationCandidates(results []watchlistapi.SeriesGraphSearchResult, title string, matchID int64) []watchlistapi.SeriesGraphSearchResult {
	const maxDetailChecks = 12

	candidates := make([]watchlistapi.SeriesGraphSearchResult, 0, len(results))
	seen := make(map[int64]bool, len(results))
	for _, result := range results {
		if result.Id <= 0 || seen[result.Id] || !seriesGraphTitleMatches(result, title) {
			continue
		}
		seen[result.Id] = true
		candidates = append(candidates, result)
	}
	sort.SliceStable(candidates, func(i, j int) bool {
		iBest, jBest := candidates[i].Id == matchID, candidates[j].Id == matchID
		if iBest != jBest {
			return iBest
		}
		iPopularity := float64(lo.FromPtr(candidates[i].Popularity))
		jPopularity := float64(lo.FromPtr(candidates[j].Popularity))
		if iPopularity != jPopularity {
			return iPopularity > jPopularity
		}
		return candidates[i].Id < candidates[j].Id
	})
	if len(candidates) > maxDetailChecks {
		candidates = candidates[:maxDetailChecks]
	}
	return candidates
}

func seriesGraphShowFromSearch(result watchlistapi.SeriesGraphSearchResult) watchlistapi.SeriesGraphShow {
	show := watchlistapi.SeriesGraphShow{Id: result.Id, Name: result.Name}
	show.Year = lo.EmptyableToPtr(firstFour(lo.FromPtr(result.FirstAirDate)))
	show.Synopsis = lo.EmptyableToPtr(strings.TrimSpace(lo.FromPtr(result.Overview)))
	return show
}

func seriesGraphShowFromPayload(payload seriesGraphShowPayload, fallbackID int64) watchlistapi.SeriesGraphShow {
	show := watchlistapi.SeriesGraphShow{Id: fallbackID, Name: strings.TrimSpace(payload.Name)}
	if payload.ID > 0 {
		show.Id = payload.ID
	}
	show.Year = lo.EmptyableToPtr(firstFour(payload.FirstAirDate))
	show.Synopsis = lo.EmptyableToPtr(strings.TrimSpace(payload.Overview))
	show.ImdbId = lo.EmptyableToPtr(strings.TrimSpace(payload.ExternalIDs.IMDbID))
	return show
}

func firstFour(date string) string {
	date = strings.TrimSpace(date)
	if len(date) < 4 {
		return date
	}
	return date[:4]
}

func seriesGraphSeasonsFromPayload(payload []seriesGraphSeasonPayload) []watchlistapi.SeriesGraphSeason {
	seasons := make([]watchlistapi.SeriesGraphSeason, 0, len(payload))
	for _, season := range payload {
		if season.SeasonNumber <= 0 {
			continue
		}
		episodes := make([]watchlistapi.SeriesGraphEpisode, 0, len(season.Episodes))
		sumRating := 0.0
		rated := 0
		for _, payloadEpisode := range season.Episodes {
			episode := watchlistapi.SeriesGraphEpisode{
				SeasonNumber:  season.SeasonNumber,
				EpisodeNumber: payloadEpisode.EpisodeNumber,
				Name:          lo.EmptyableToPtr(strings.TrimSpace(payloadEpisode.Name)),
				AirDate:       lo.EmptyableToPtr(strings.TrimSpace(payloadEpisode.AirDate)),
				Overview:      lo.EmptyableToPtr(strings.TrimSpace(payloadEpisode.Overview)),
				Tconst:        lo.EmptyableToPtr(strings.TrimSpace(payloadEpisode.Tconst)),
			}
			rating := 0.0
			switch {
			case payloadEpisode.IMDbRating != nil:
				rating = *payloadEpisode.IMDbRating
			case payloadEpisode.VoteAverage != nil:
				rating = *payloadEpisode.VoteAverage
			}
			if rating > 0 {
				episode.Rating = lo.ToPtr(float32(rating))
				sumRating += rating
				rated++
			}
			votes := 0
			if payloadEpisode.IMDbVotes != nil {
				votes = *payloadEpisode.IMDbVotes
			} else if payloadEpisode.NumVotes != nil {
				votes = *payloadEpisode.NumVotes
			}
			if votes > 0 {
				episode.Votes = lo.ToPtr(votes)
			}
			episodes = append(episodes, episode)
		}
		sort.SliceStable(episodes, func(i, j int) bool {
			return episodes[i].EpisodeNumber < episodes[j].EpisodeNumber
		})
		// IMDb sometimes lists a season whose episodes carry no rating at all
		// (announced or unreleased). It has nothing to plot, so it must not add
		// an empty column or shift the "next season" calculation.
		if rated == 0 {
			continue
		}
		seasons = append(seasons, watchlistapi.SeriesGraphSeason{
			SeasonNumber:  season.SeasonNumber,
			AverageRating: lo.ToPtr(float32(sumRating / float64(rated))),
			Episodes:      episodes,
		})
	}
	sort.SliceStable(seasons, func(i, j int) bool {
		return seasons[i].SeasonNumber < seasons[j].SeasonNumber
	})
	return seasons
}

func (client *SeriesGraphClient) Get(ctx context.Context, endpoint string, query url.Values, out any) error {
	target := strings.TrimRight(client.ApiURL, "/") + "/" + endpoint
	if len(query) > 0 {
		target += "?" + query.Encode()
	}

	body, err := core.RetryProvider(ctx, client.attempts, client.BaseDelay, core.IsTransientProviderError,
		func() ([]byte, error) { return client.getOnce(ctx, target) })
	if err != nil {
		return err
	}
	if err := json.Unmarshal(body, out); err != nil {
		return fmt.Errorf("decode seriesgraph %s: %w", target, err)
	}
	return nil
}

func (client *SeriesGraphClient) getOnce(ctx context.Context, target string) ([]byte, error) {
	request, err := http.NewRequestWithContext(ctx, http.MethodGet, target, nil)
	if err != nil {
		return nil, err
	}
	request.Header.Set("User-Agent", "Mozilla/5.0 (X11; Linux x86_64) mymedia/1.0")
	request.Header.Set("Accept", "application/json")
	response, err := core.HttpClient.Do(request)
	if err != nil {
		return nil, err
	}
	defer func() { _ = response.Body.Close() }()
	if response.StatusCode < 200 || response.StatusCode >= 300 {
		return nil, core.ProviderStatusError{Provider: "seriesgraph", Status: response.StatusCode}
	}
	return io.ReadAll(response.Body)
}

type seriesGraphSearchPayload struct {
	Results []struct {
		ID           int64   `json:"id"`
		Name         string  `json:"name"`
		OriginalName string  `json:"original_name"`
		Popularity   float64 `json:"popularity"`
		FirstAirDate string  `json:"first_air_date"`
		Overview     string  `json:"overview"`
		PosterPath   string  `json:"poster_path"`
	} `json:"results"`
}

type seriesGraphShowPayload struct {
	ID           int64  `json:"id"`
	Name         string `json:"name"`
	FirstAirDate string `json:"first_air_date"`
	Overview     string `json:"overview"`
	ExternalIDs  struct {
		IMDbID string `json:"imdb_id"`
	} `json:"external_ids"`
}

type seriesGraphSeasonPayload struct {
	SeasonNumber int `json:"season_number"`
	Episodes     []struct {
		EpisodeNumber int      `json:"episode_number"`
		Name          string   `json:"name"`
		IMDbRating    *float64 `json:"imdb_rating"`
		VoteAverage   *float64 `json:"vote_average"`
		IMDbVotes     *int     `json:"imdb_votes"`
		NumVotes      *int     `json:"num_votes"`
		AirDate       string   `json:"air_date"`
		Overview      string   `json:"overview"`
		Tconst        string   `json:"tconst"`
	} `json:"episodes"`
}
