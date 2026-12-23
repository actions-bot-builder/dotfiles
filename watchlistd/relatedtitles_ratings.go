// Shared OMDb score cache behind related-title ratings.

package watchlist

import (
	"context"
	"encoding/json/v2"
	"log/slog"
	"os"
	"time"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
)

// Scores live outside the sidecars (which stay Wikidata's) and are persisted:
// a restart must not turn the next dialog open into an OMDb refetch.
const (
	relatedRatingsMaxAge     = 14 * 24 * time.Hour
	relatedRatingsMaxEntries = 512
	// One shared budget: a slow OMDb must not stall the dialog per card.
	relatedRatingsBudget = 6 * time.Second

	relatedRatingsFileName    = "related_ratings.json"
	relatedRatingsFileVersion = 1
)

type imdbRating struct {
	rating float32
	votes  int
}

type imdbRatingEntry struct {
	score   imdbRating
	fetched time.Time
}

type imdbRatingsCache struct {
	mu      watchlistMutex
	entries map[string]imdbRatingEntry
	// Empty disables persistence (unit tests).
	storePath string
	loaded    bool
}

type imdbRatingsFileEntry struct {
	Rating    float32   `json:"rating"`
	Votes     int       `json:"votes"`
	FetchedAt time.Time `json:"fetched_at"`
}

type imdbRatingsFile struct {
	Version int                             `json:"version"`
	Entries map[string]imdbRatingsFileEntry `json:"entries"`
}

func newIMDbRatingsCache() *imdbRatingsCache {
	return &imdbRatingsCache{entries: make(map[string]imdbRatingEntry)}
}

func newIMDbRatingsCacheAt(storePath string) *imdbRatingsCache {
	return &imdbRatingsCache{entries: make(map[string]imdbRatingEntry), storePath: storePath}
}

// Scores are derived per machine like the feed, so they belong with the caches.
func relatedRatingsPath() string {
	return getProviderCheckCachePath(relatedRatingsFileName)
}

// A provider failure is not cached, so the next open retries instead of hiding
// the score for two weeks.
func (cache *imdbRatingsCache) get(ctx context.Context, imdbID string) (imdbRating, bool) {
	key := cleanID(imdbID)
	if key == "" {
		return imdbRating{}, false
	}
	cache.mu.Lock()
	cache.loadLocked()
	entry, cached := cache.entries[key]
	cache.mu.Unlock()
	if cached && time.Since(entry.fetched) < relatedRatingsMaxAge {
		return entry.score, true
	}

	title, err := lookupOMDbTitle(ctx, key)
	if err != nil {
		return imdbRating{}, false
	}
	score, ok := title.imdbScore()
	if !ok {
		return imdbRating{}, false
	}
	cache.mu.Lock()
	cache.evictOldestLocked()
	cache.entries[key] = imdbRatingEntry{score: score, fetched: time.Now()}
	cache.persistLocked()
	cache.mu.Unlock()
	return score, true
}

// peek returns a fresh stored score without contacting OMDb.
func (cache *imdbRatingsCache) peek(imdbID string) (imdbRating, bool) {
	key := cleanID(imdbID)
	if key == "" {
		return imdbRating{}, false
	}
	cache.mu.Lock()
	defer cache.mu.Unlock()
	cache.loadLocked()
	entry, cached := cache.entries[key]
	if !cached || time.Since(entry.fetched) >= relatedRatingsMaxAge {
		return imdbRating{}, false
	}
	return entry.score, true
}

func (cache *imdbRatingsCache) evictOldestLocked() {
	if len(cache.entries) < relatedRatingsMaxEntries {
		return
	}
	oldestKey := ""
	var oldest time.Time
	for key, entry := range cache.entries {
		if oldestKey == "" || entry.fetched.Before(oldest) {
			oldestKey, oldest = key, entry.fetched
		}
	}
	delete(cache.entries, oldestKey)
}

func (cache *imdbRatingsCache) loadLocked() {
	if cache.loaded {
		return
	}
	cache.loaded = true
	if cache.storePath == "" {
		return
	}
	data, err := os.ReadFile(cache.storePath)
	if err != nil {
		if !os.IsNotExist(err) {
			slog.Warn("Watchlist: failed to read related ratings cache", "error", err)
		}
		return
	}
	var stored imdbRatingsFile
	if err := json.Unmarshal(data, &stored); err != nil || stored.Version != relatedRatingsFileVersion {
		return
	}
	for key, entry := range stored.Entries {
		if entry.FetchedAt.IsZero() || time.Since(entry.FetchedAt) >= relatedRatingsMaxAge {
			continue
		}
		cache.entries[key] = imdbRatingEntry{
			score:   imdbRating{rating: entry.Rating, votes: entry.Votes},
			fetched: entry.FetchedAt,
		}
	}
}

func (cache *imdbRatingsCache) persistLocked() {
	if cache.storePath == "" {
		return
	}
	stored := imdbRatingsFile{
		Version: relatedRatingsFileVersion,
		Entries: make(map[string]imdbRatingsFileEntry, len(cache.entries)),
	}
	for key, entry := range cache.entries {
		stored.Entries[key] = imdbRatingsFileEntry{
			Rating:    entry.score.rating,
			Votes:     entry.score.votes,
			FetchedAt: entry.fetched.UTC(),
		}
	}
	if err := writeJSONSidecar(cache.storePath, stored, json.Deterministic(true)); err != nil {
		slog.Warn("Watchlist: failed to write related ratings cache", "error", err)
	}
}

func attachIMDbRatings(ctx context.Context, cache *imdbRatingsCache,
	titles []watchlistapi.RelatedTitle,
) []watchlistapi.RelatedTitle {
	if cache == nil || len(titles) == 0 {
		return titles
	}
	ctx, cancel := context.WithTimeout(ctx, relatedRatingsBudget)
	defer cancel()
	enriched := make([]watchlistapi.RelatedTitle, len(titles))
	copy(enriched, titles)
	for index := range enriched {
		if ctx.Err() != nil {
			return enriched
		}
		score, ok := cache.get(ctx, enriched[index].Id)
		if !ok {
			continue
		}
		rating := score.rating
		enriched[index].ImdbRating = &rating
		if score.votes > 0 {
			votes := score.votes
			enriched[index].ImdbVotes = &votes
		}
	}
	return enriched
}

// attachCachedIMDbRatings fills scores from the stored cache only. It is used
// by cache-only reads that must never trigger an OMDb lookup.
func attachCachedIMDbRatings(cache *imdbRatingsCache,
	titles []watchlistapi.RelatedTitle,
) []watchlistapi.RelatedTitle {
	if cache == nil || len(titles) == 0 {
		return titles
	}
	enriched := make([]watchlistapi.RelatedTitle, len(titles))
	copy(enriched, titles)
	for index := range enriched {
		score, ok := cache.peek(enriched[index].Id)
		if !ok {
			continue
		}
		rating := score.rating
		enriched[index].ImdbRating = &rating
		if score.votes > 0 {
			votes := score.votes
			enriched[index].ImdbVotes = &votes
		}
	}
	return enriched
}
