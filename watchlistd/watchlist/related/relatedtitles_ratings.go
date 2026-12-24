// Shared OMDb score cache behind related-title ratings.

package related

import (
	"context"
	"encoding/json/v2"
	"log/slog"
	"os"
	"time"

	catalogue "github.com/actions-bot-builder/dotfiles/watchlistd/catalogue"
	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
)

// Scores live outside the sidecars (which stay Wikidata's) and are persisted:
// a restart must not turn the next dialog open into an OMDb refetch.
const (
	RelatedRatingsMaxAge     = 14 * 24 * time.Hour
	relatedRatingsMaxEntries = 512
	// One shared budget: a slow OMDb must not stall the dialog per card.
	relatedRatingsBudget = 6 * time.Second

	relatedRatingsFileName    = "related_ratings.json"
	relatedRatingsFileVersion = 1
)

type ImdbRatingEntry struct {
	Score   catalogue.ImdbRating
	Fetched time.Time
}

type ImdbRatingsCache struct {
	Mu      core.WatchlistMutex
	Entries map[string]ImdbRatingEntry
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

func NewIMDbRatingsCache() *ImdbRatingsCache {
	return &ImdbRatingsCache{Entries: make(map[string]ImdbRatingEntry)}
}

func NewIMDbRatingsCacheAt(storePath string) *ImdbRatingsCache {
	return &ImdbRatingsCache{Entries: make(map[string]ImdbRatingEntry), storePath: storePath}
}

// Scores are derived per machine like the feed, so they belong with the caches.
func RelatedRatingsPath() string {
	return core.GetProviderCheckCachePath(relatedRatingsFileName)
}

// A provider failure is not cached, so the next open retries instead of hiding
// the score for two weeks.
func (cache *ImdbRatingsCache) Get(ctx context.Context, imdbID string) (catalogue.ImdbRating, bool) {
	key := core.CleanID(imdbID)
	if key == "" {
		return catalogue.ImdbRating{}, false
	}
	cache.Mu.Lock()
	cache.loadLocked()
	entry, cached := cache.Entries[key]
	cache.Mu.Unlock()
	if cached && time.Since(entry.Fetched) < RelatedRatingsMaxAge {
		return entry.Score, true
	}

	title, err := catalogue.LookupOMDbTitle(ctx, key)
	if err != nil {
		return catalogue.ImdbRating{}, false
	}
	score, ok := title.ImdbScore()
	if !ok {
		return catalogue.ImdbRating{}, false
	}
	cache.Mu.Lock()
	cache.evictOldestLocked()
	cache.Entries[key] = ImdbRatingEntry{Score: score, Fetched: time.Now()}
	cache.PersistLocked()
	cache.Mu.Unlock()
	return score, true
}

// peek returns a fresh stored score without contacting OMDb.
func (cache *ImdbRatingsCache) Peek(imdbID string) (catalogue.ImdbRating, bool) {
	key := core.CleanID(imdbID)
	if key == "" {
		return catalogue.ImdbRating{}, false
	}
	cache.Mu.Lock()
	defer cache.Mu.Unlock()
	cache.loadLocked()
	entry, cached := cache.Entries[key]
	if !cached || time.Since(entry.Fetched) >= RelatedRatingsMaxAge {
		return catalogue.ImdbRating{}, false
	}
	return entry.Score, true
}

func (cache *ImdbRatingsCache) evictOldestLocked() {
	if len(cache.Entries) < relatedRatingsMaxEntries {
		return
	}
	oldestKey := ""
	var oldest time.Time
	for key, entry := range cache.Entries {
		if oldestKey == "" || entry.Fetched.Before(oldest) {
			oldestKey, oldest = key, entry.Fetched
		}
	}
	delete(cache.Entries, oldestKey)
}

func (cache *ImdbRatingsCache) loadLocked() {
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
		if entry.FetchedAt.IsZero() || time.Since(entry.FetchedAt) >= RelatedRatingsMaxAge {
			continue
		}
		cache.Entries[key] = ImdbRatingEntry{
			Score:   catalogue.ImdbRating{Rating: entry.Rating, Votes: entry.Votes},
			Fetched: entry.FetchedAt,
		}
	}
}

func (cache *ImdbRatingsCache) PersistLocked() {
	if cache.storePath == "" {
		return
	}
	stored := imdbRatingsFile{
		Version: relatedRatingsFileVersion,
		Entries: make(map[string]imdbRatingsFileEntry, len(cache.Entries)),
	}
	for key, entry := range cache.Entries {
		stored.Entries[key] = imdbRatingsFileEntry{
			Rating:    entry.Score.Rating,
			Votes:     entry.Score.Votes,
			FetchedAt: entry.Fetched.UTC(),
		}
	}
	if err := core.WriteJSONSidecar(cache.storePath, stored, json.Deterministic(true)); err != nil {
		slog.Warn("Watchlist: failed to write related ratings cache", "error", err)
	}
}

func AttachIMDbRatings(ctx context.Context, cache *ImdbRatingsCache,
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
		score, ok := cache.Get(ctx, enriched[index].Id)
		if !ok {
			continue
		}
		rating := score.Rating
		enriched[index].ImdbRating = &rating
		if score.Votes > 0 {
			votes := score.Votes
			enriched[index].ImdbVotes = &votes
		}
	}
	return enriched
}

// attachCachedIMDbRatings fills scores from the stored cache only. It is used
// by cache-only reads that must never trigger an OMDb lookup.
func AttachCachedIMDbRatings(cache *ImdbRatingsCache,
	titles []watchlistapi.RelatedTitle,
) []watchlistapi.RelatedTitle {
	if cache == nil || len(titles) == 0 {
		return titles
	}
	enriched := make([]watchlistapi.RelatedTitle, len(titles))
	copy(enriched, titles)
	for index := range enriched {
		score, ok := cache.Peek(enriched[index].Id)
		if !ok {
			continue
		}
		rating := score.Rating
		enriched[index].ImdbRating = &rating
		if score.Votes > 0 {
			votes := score.Votes
			enriched[index].ImdbVotes = &votes
		}
	}
	return enriched
}
