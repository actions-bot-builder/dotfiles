// Provider scores for tracked titles, cached per machine and refreshed on the
// provider-check schedule. Ratings are derived data: they ride along on item
// responses but are never journaled.

package watchlist

import (
	"context"
	"encoding/json/v2"
	"errors"
	"log/slog"
	"maps"
	"os"
	"slices"
	"strings"
	"time"

	"github.com/samber/lo"
)

const (
	itemRatingsFileName = "item_ratings.json"
	// Version 2 discards scores cached from OMDb, whose IMDb fields can lag the
	// title page by weeks. Bumping the version forces one live re-read.
	itemRatingsFileVersion = 2
	// A finished title's score only shifts with retroactive votes. An airing
	// anime's average moves with every episode, so it expires sooner.
	itemRatingMaxAge       = 7 * 24 * time.Hour
	itemAiringRatingMaxAge = 6 * time.Hour
)

var imdbRequestInterval = time.Second

type itemRatingRecord struct {
	ImdbRating    *float32  `json:"imdb_rating,omitempty"`
	ImdbVotes     *int64    `json:"imdb_votes,omitempty"`
	AnilistRating *float32  `json:"anilist_rating,omitempty"`
	AnilistVotes  *int64    `json:"anilist_votes,omitempty"`
	AnilistID     *int64    `json:"anilist_id,omitempty"`
	AnilistSeason *int64    `json:"anilist_season,omitempty"`
	FetchedAt     time.Time `json:"fetched_at"`
}

type itemRatingsFile struct {
	Version int                         `json:"version"`
	Entries map[string]itemRatingRecord `json:"entries"`
}

type itemRatingsCache struct {
	path      string
	mu        watchlistMutex
	entries   map[string]itemRatingRecord
	loaded    bool
	imdbPacer *aniListPacer
}

func newItemRatingsCacheAt(path string) *itemRatingsCache {
	return &itemRatingsCache{path: path, imdbPacer: newAniListPacer(imdbRequestInterval)}
}

// overlay adds cached scores to response copies. Reading never contacts providers.
func (cache *itemRatingsCache) overlay(items []MediaItem) []MediaItem {
	if cache == nil {
		return items
	}
	for i := range items {
		record, ok := cache.peek(items[i].ID)
		if !ok {
			continue
		}
		items[i].ImdbRating = record.ImdbRating
		items[i].ImdbVotes = record.ImdbVotes
		items[i].AnilistRating = record.AnilistRating
		items[i].AnilistVotes = record.AnilistVotes
		items[i].AnilistID = record.AnilistID
		items[i].AnilistSeason = record.AnilistSeason
	}
	return items
}

func (cache *itemRatingsCache) peek(id string) (itemRatingRecord, bool) {
	if cache == nil {
		return itemRatingRecord{}, false
	}
	key := cleanID(id)
	if key == "" {
		return itemRatingRecord{}, false
	}
	cache.mu.Lock()
	defer cache.mu.Unlock()
	cache.loadLocked()
	record, ok := cache.entries[key]
	return record, ok
}

// refreshAll is the scheduled pass: it fetches stale or missing scores and
// leaves provider failures for the next run.
func (cache *itemRatingsCache) refreshAll(ctx context.Context) int {
	if cache == nil {
		return 0
	}
	items := loadItemsForRatingRefresh() //nolint:contextcheck // Event-store reads have no context parameter; the pass checks ctx between provider requests.
	orders := loadRatingWatchOrders()
	// Built once per sweep; the resolver looks up linked ids for every item.
	byID := watchOrderItemsByID(items)
	anilist := NewAniListClient("", nil)
	refreshed := 0
	for _, item := range items {
		if ctx.Err() != nil {
			break
		}
		if !isRatableItem(item) || cache.itemRatingIsFresh(item) {
			continue
		}
		if cache.refreshWith(ctx, item, orders, items, byID, anilist) {
			refreshed++
		}
	}
	return refreshed
}

// refresh handles the per-item pass so a manual metadata refresh does not wait
// for the next scheduled cycle.
func (cache *itemRatingsCache) refresh(ctx context.Context, item MediaItem) {
	if cache == nil {
		return
	}
	if !isRatableItem(item) {
		return
	}
	media := LoadItems()
	cache.refreshWith(ctx, item, loadRatingWatchOrders(), media, watchOrderItemsByID(media),
		NewAniListClient("", nil))
}

func (cache *itemRatingsCache) refreshWith(ctx context.Context, item MediaItem,
	orders map[string]WatchOrderRecord, media []MediaItem, byID map[string]MediaItem,
	anilist *AniListClient,
) bool {
	if cache == nil {
		return false
	}
	record := itemRatingRecord{FetchedAt: time.Now().UTC()}
	asked, answered := 0, 0

	if strings.HasPrefix(cleanID(item.ID), providerPrefixIMDb) {
		if cache.imdbPacer != nil {
			if err := cache.imdbPacer.wait(ctx); err != nil {
				return false
			}
		}
		asked++
		// OMDb's score can lag the live title page by weeks, so the scheduled
		// pass reads IMDb's own summary instead.
		score, err := lookupIMDbRating(ctx, item.ID)
		if errors.Is(err, errIMDbTitleMissing) {
			// IMDb knowing no such title is an answer, not a failure.
			answered++
		} else if err == nil {
			answered++
			if score.rating > 0 {
				rating := score.rating
				record.ImdbRating = &rating
				if score.votes > 0 {
					votes := int64(score.votes)
					record.ImdbVotes = &votes
				}
			}
		}
	}

	if target, ok := animeRatingTargetFor(item, orders, byID, media); ok && target.id > 0 {
		asked++
		mediaID := int64(target.id)
		record.AnilistID = &mediaID
		if target.season > 0 {
			season := int64(target.season)
			record.AnilistSeason = &season
		}
		if rating, err := anilist.FetchAnimeRating(ctx, target.id); err == nil {
			answered++
			if rating != nil {
				value := rating.Rating
				record.AnilistRating = &value
				if rating.Votes > 0 {
					votes := rating.Votes
					record.AnilistVotes = &votes
				}
			}
		}
	}

	if asked > 0 && answered == 0 {
		// Nothing answered: leave the cache alone so the next pass retries.
		return false
	}
	cache.store(item.ID, record)
	return true
}

func isRatableItem(item MediaItem) bool {
	if !item.IsTV() && !item.IsMovie() {
		return false
	}
	return !lo.FromPtr(item.IsDeleted) && !lo.FromPtr(item.IsIgnored)
}

func (cache *itemRatingsCache) itemRatingIsFresh(item MediaItem) bool {
	record, ok := cache.peek(item.ID)
	if !ok {
		return false
	}
	return time.Since(record.FetchedAt) < itemRatingMaxAgeFor(item)
}

func itemRatingMaxAgeFor(item MediaItem) time.Duration {
	if isAnimeTagged(item) && item.hasStatus(mediaStatusAiring) {
		return itemAiringRatingMaxAge
	}
	return itemRatingMaxAge
}

func (cache *itemRatingsCache) store(id string, record itemRatingRecord) {
	if cache == nil {
		return
	}
	key := cleanID(id)
	if key == "" {
		return
	}
	cache.mu.Lock()
	defer cache.mu.Unlock()
	cache.loadLocked()
	cache.entries[key] = record
	cache.persistLocked()
}

func (cache *itemRatingsCache) loadLocked() {
	if cache.loaded {
		return
	}
	cache.loaded = true
	cache.entries = make(map[string]itemRatingRecord)
	data, err := os.ReadFile(cache.path)
	if err != nil {
		if !os.IsNotExist(err) {
			slog.Warn("Watchlist: failed to read item ratings cache", "error", err)
		}
		return
	}
	var stored itemRatingsFile
	if err := json.Unmarshal(data, &stored); err != nil || stored.Version != itemRatingsFileVersion {
		return
	}
	for key, record := range stored.Entries {
		cache.entries[key] = record
	}
}

func (cache *itemRatingsCache) persistLocked() {
	stored := itemRatingsFile{
		Version: itemRatingsFileVersion,
		Entries: cache.entries,
	}
	if err := writeJSONSidecar(cache.path, stored); err != nil {
		slog.Warn("Watchlist: failed to write item ratings cache", "error", err)
	}
}

// loadRatingWatchOrders treats an unreadable file as no records: ratings are an
// optional extra and must not fail the refresh.
func loadRatingWatchOrders() map[string]WatchOrderRecord {
	orders, err := LoadWatchOrders(getBaseDir())
	if err != nil {
		return nil
	}
	return orders
}

// animeRatingTarget is the AniList media entry behind a tracked title, with the
// season number the watch order gives it (0 when unknown).
type animeRatingTarget struct {
	id     uint64
	season int
}

// animeRatingTargetFor resolves the AniList season entry a title stands for. A
// row that owns a whole franchise follows the airing season; a row that is one
// season keeps that season's own entry. Watched progress is never consulted: it
// says how far the viewer is, not which season the title is.
func animeRatingTargetFor(item MediaItem, orders map[string]WatchOrderRecord,
	byID map[string]MediaItem, media []MediaItem,
) (animeRatingTarget, bool) {
	if (!item.IsTV() && !item.IsMovie()) || !isAnimeItem(item, orders) {
		return animeRatingTarget{}, false
	}
	record, _, found := FindWatchOrderRecord(orders, item.ID, watchOrderAniListID(item.ID), item.Title)
	if found {
		seasons := BuildWatchOrderSeasons(record)
		owner := strings.TrimSpace(record.WatchlistID)
		if owner == "" || strings.EqualFold(owner, item.ID) {
			if node, ok := franchiseRatingEntry(record, seasons, byID, media, item.ID); ok {
				return animeRatingTarget{id: node.ID, season: seasons.NumberByEntry[node.ID]}, true
			}
		}
		if entry, ok := watchOrderEntryExplicitlyLinkedTo(record, item.ID, byID, media); ok {
			mediaID := uint64(entry.ID)
			return animeRatingTarget{id: mediaID, season: seasons.NumberByEntry[mediaID]}, true
		}
		if mediaID := uint64(record.AniListID); mediaID > 0 {
			return animeRatingTarget{id: mediaID, season: seasons.NumberByEntry[mediaID]}, true
		}
	}
	if target, ok := ratingTargetOutsideRecord(item.ID, orders, byID, media); ok {
		return target, true
	}
	if mediaID := watchOrderAniListID(item.ID); mediaID > 0 {
		return animeRatingTarget{id: mediaID}, true
	}
	return animeRatingTarget{}, false
}

func ratingTargetOutsideRecord(itemID string, orders map[string]WatchOrderRecord,
	byID map[string]MediaItem, media []MediaItem,
) (animeRatingTarget, bool) {
	// Map order must not decide which season answers a title.
	for _, key := range slices.Sorted(maps.Keys(orders)) {
		record := orders[key]
		entry, ok := watchOrderEntryExplicitlyLinkedTo(record, itemID, byID, media)
		if !ok {
			continue
		}
		mediaID := uint64(entry.ID)
		return animeRatingTarget{
			id:     mediaID,
			season: BuildWatchOrderSeasons(record).NumberByEntry[mediaID],
		}, true
	}
	return animeRatingTarget{}, false
}

// franchiseRatingEntry picks the season a franchise row represents: the one
// AniList says is still airing, else the newest season. A season that is itself
// another watchlist row is left to that row.
func franchiseRatingEntry(record WatchOrderRecord, seasons WatchOrderSeasons,
	byID map[string]MediaItem, media []MediaItem, itemID string,
) (WatchOrderNode, bool) {
	ownedByAnotherRow := func(entry WatchOrderStoredEntry) bool {
		linked, ok := watchOrderEntryExplicitLink(record, entry, byID, media)
		return ok && !strings.EqualFold(linked.ID, itemID)
	}
	if node, ok := LatestAiringEntry(record); ok {
		entry, stored := watchOrderEntryByID(record, node.ID)
		if !stored || !ownedByAnotherRow(entry) {
			return node, true
		}
	}

	var best WatchOrderNode
	bestSeason := -1
	for _, stored := range record.Items {
		entry := watchOrderEntryWithOverrides(record, stored)
		if entry.Section != WatchOrderSectionMain || !entry.ToNode().IsVideoFormat() ||
			watchOrderEntryIgnored(record, entry) || ownedByAnotherRow(entry) {
			continue
		}
		season, counted := seasons.NumberByEntry[uint64(entry.ID)]
		if !counted {
			// A film or OVA has no watch-order season; its title is the only
			// numbering it can have.
			season = int(parseSeasonNumber(entry.ToNode().DisplayTitle()))
		}
		node := entry.ToNode()
		if season < bestSeason || (season == bestSeason && compareNodes(node, best) <= 0) {
			continue
		}
		best, bestSeason = node, season
	}
	return best, bestSeason >= 0
}

func watchOrderEntryByID(record WatchOrderRecord, mediaID uint64) (WatchOrderStoredEntry, bool) {
	index, found := record.watchOrderEntryIndex(mediaID)
	if !found {
		return WatchOrderStoredEntry{}, false
	}
	return watchOrderEntryWithOverrides(record, record.Items[index]), true
}

func watchOrderEntryExplicitlyLinkedTo(record WatchOrderRecord, itemID string,
	byID map[string]MediaItem, media []MediaItem,
) (WatchOrderStoredEntry, bool) {
	for _, stored := range record.Items {
		entry := watchOrderEntryWithOverrides(record, stored)
		linked, ok := watchOrderEntryExplicitLink(record, entry, byID, media)
		if ok && strings.EqualFold(linked.ID, itemID) {
			return entry, true
		}
	}
	return WatchOrderStoredEntry{}, false
}
