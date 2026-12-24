// Provider scores for tracked titles, cached per machine and refreshed on the
// provider-check schedule. Ratings are derived data: they ride along on item
// responses but are never journaled.

package catalogue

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

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	storage "github.com/actions-bot-builder/dotfiles/watchlistd/storage"
	watchorder "github.com/actions-bot-builder/dotfiles/watchlistd/watchorder"
	"github.com/samber/lo"
)

const (
	ItemRatingsFileName = "item_ratings.json"
	// Version 2 discards scores cached from OMDb, whose IMDb fields can lag the
	// title page by weeks. Bumping the version forces one live re-read.
	itemRatingsFileVersion = 2
	// A finished title's score only shifts with retroactive votes. An airing
	// anime's average moves with every episode, so it expires sooner.
	itemRatingMaxAge       = 7 * 24 * time.Hour
	itemAiringRatingMaxAge = 6 * time.Hour
)

var ImdbRequestInterval = time.Second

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

type ItemRatingsCache struct {
	Path      string
	mu        core.WatchlistMutex
	entries   map[string]itemRatingRecord
	loaded    bool
	imdbPacer *watchorder.AniListPacer
}

func NewItemRatingsCacheAt(path string) *ItemRatingsCache {
	return &ItemRatingsCache{Path: path, imdbPacer: watchorder.NewAniListPacer(ImdbRequestInterval)}
}

// overlay adds cached scores to response copies. Reading never contacts providers.
func (cache *ItemRatingsCache) Overlay(items []core.MediaItem) []core.MediaItem {
	if cache == nil {
		return items
	}
	for i := range items {
		record, ok := cache.Peek(items[i].ID)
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

func (cache *ItemRatingsCache) Peek(id string) (itemRatingRecord, bool) {
	if cache == nil {
		return itemRatingRecord{}, false
	}
	key := core.CleanID(id)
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
func (cache *ItemRatingsCache) RefreshAll(ctx context.Context) int {
	if cache == nil {
		return 0
	}
	items := storage.LoadItemsForRatingRefresh() //nolint:contextcheck // Event-store reads have no context parameter; the pass checks ctx between provider requests.
	orders := loadRatingWatchOrders()
	// Built once per sweep; the resolver looks up linked ids for every item.
	byID := watchorder.WatchOrderItemsByID(items)
	anilist := watchorder.NewAniListClient("", nil)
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
func (cache *ItemRatingsCache) Refresh(ctx context.Context, item core.MediaItem) {
	if cache == nil {
		return
	}
	if !isRatableItem(item) {
		return
	}
	media := storage.LoadItems()
	cache.refreshWith(ctx, item, loadRatingWatchOrders(), media, watchorder.WatchOrderItemsByID(media),
		watchorder.NewAniListClient("", nil))
}

func (cache *ItemRatingsCache) refreshWith(ctx context.Context, item core.MediaItem,
	orders map[string]watchorder.WatchOrderRecord, media []core.MediaItem, byID map[string]core.MediaItem,
	anilist *watchorder.AniListClient,
) bool {
	if cache == nil {
		return false
	}
	record := itemRatingRecord{FetchedAt: time.Now().UTC()}
	asked, answered := 0, 0

	if strings.HasPrefix(core.CleanID(item.ID), core.ProviderPrefixIMDb) {
		if cache.imdbPacer != nil {
			if err := cache.imdbPacer.Wait(ctx); err != nil {
				return false
			}
		}
		asked++
		// OMDb's score can lag the live title page by weeks, so the scheduled
		// pass reads IMDb's own summary instead.
		score, err := LookupIMDbRating(ctx, item.ID)
		if errors.Is(err, ErrIMDbTitleMissing) {
			// IMDb knowing no such title is an answer, not a failure.
			answered++
		} else if err == nil {
			answered++
			if score.Rating > 0 {
				rating := score.Rating
				record.ImdbRating = &rating
				if score.Votes > 0 {
					votes := int64(score.Votes)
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

func isRatableItem(item core.MediaItem) bool {
	if !item.IsTV() && !item.IsMovie() {
		return false
	}
	return !lo.FromPtr(item.IsDeleted) && !lo.FromPtr(item.IsIgnored)
}

func (cache *ItemRatingsCache) itemRatingIsFresh(item core.MediaItem) bool {
	record, ok := cache.Peek(item.ID)
	if !ok {
		return false
	}
	return time.Since(record.FetchedAt) < itemRatingMaxAgeFor(item)
}

func itemRatingMaxAgeFor(item core.MediaItem) time.Duration {
	if core.IsAnimeTagged(item) && item.HasStatus(core.MediaStatusAiring) {
		return itemAiringRatingMaxAge
	}
	return itemRatingMaxAge
}

func (cache *ItemRatingsCache) store(id string, record itemRatingRecord) {
	if cache == nil {
		return
	}
	key := core.CleanID(id)
	if key == "" {
		return
	}
	cache.mu.Lock()
	defer cache.mu.Unlock()
	cache.loadLocked()
	cache.entries[key] = record
	cache.PersistLocked()
}

func (cache *ItemRatingsCache) loadLocked() {
	if cache.loaded {
		return
	}
	cache.loaded = true
	cache.entries = make(map[string]itemRatingRecord)
	data, err := os.ReadFile(cache.Path)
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

func (cache *ItemRatingsCache) PersistLocked() {
	stored := itemRatingsFile{
		Version: itemRatingsFileVersion,
		Entries: cache.entries,
	}
	if err := core.WriteJSONSidecar(cache.Path, stored); err != nil {
		slog.Warn("Watchlist: failed to write item ratings cache", "error", err)
	}
}

// loadRatingWatchOrders treats an unreadable file as no records: ratings are an
// optional extra and must not fail the refresh.
func loadRatingWatchOrders() map[string]watchorder.WatchOrderRecord {
	orders, err := watchorder.LoadWatchOrders(core.GetBaseDir())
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
func animeRatingTargetFor(item core.MediaItem, orders map[string]watchorder.WatchOrderRecord,
	byID map[string]core.MediaItem, media []core.MediaItem,
) (animeRatingTarget, bool) {
	if (!item.IsTV() && !item.IsMovie()) || !watchorder.IsAnimeItem(item, orders) {
		return animeRatingTarget{}, false
	}
	record, _, found := watchorder.FindWatchOrderRecord(orders, item.ID, watchorder.WatchOrderAniListID(item.ID), item.Title)
	if found {
		seasons := watchorder.BuildWatchOrderSeasons(record)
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
	if mediaID := watchorder.WatchOrderAniListID(item.ID); mediaID > 0 {
		return animeRatingTarget{id: mediaID}, true
	}
	return animeRatingTarget{}, false
}

func ratingTargetOutsideRecord(itemID string, orders map[string]watchorder.WatchOrderRecord,
	byID map[string]core.MediaItem, media []core.MediaItem,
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
			season: watchorder.BuildWatchOrderSeasons(record).NumberByEntry[mediaID],
		}, true
	}
	return animeRatingTarget{}, false
}

// franchiseRatingEntry picks the season a franchise row represents: the one
// AniList says is still airing, else the newest season. A season that is itself
// another watchlist row is left to that row.
func franchiseRatingEntry(record watchorder.WatchOrderRecord, seasons watchorder.WatchOrderSeasons,
	byID map[string]core.MediaItem, media []core.MediaItem, itemID string,
) (watchorder.WatchOrderNode, bool) {
	ownedByAnotherRow := func(entry watchorder.WatchOrderStoredEntry) bool {
		linked, ok := watchorder.WatchOrderEntryExplicitLink(record, entry, byID, media)
		return ok && !strings.EqualFold(linked.ID, itemID)
	}
	if node, ok := watchorder.LatestAiringEntry(record); ok {
		entry, stored := watchOrderEntryByID(record, node.ID)
		if !stored || !ownedByAnotherRow(entry) {
			return node, true
		}
	}

	var best watchorder.WatchOrderNode
	bestSeason := -1
	for _, stored := range record.Items {
		entry := watchorder.WatchOrderEntryWithOverrides(record, stored)
		if entry.Section != watchorder.WatchOrderSectionMain || !entry.ToNode().IsVideoFormat() ||
			watchorder.WatchOrderEntryIgnored(record, entry) || ownedByAnotherRow(entry) {
			continue
		}
		season, counted := seasons.NumberByEntry[uint64(entry.ID)]
		if !counted {
			// A film or OVA has no watch-order season; its title is the only
			// numbering it can have.
			season = int(watchorder.ParseSeasonNumber(entry.ToNode().DisplayTitle()))
		}
		node := entry.ToNode()
		if season < bestSeason || (season == bestSeason && watchorder.CompareNodes(node, best) <= 0) {
			continue
		}
		best, bestSeason = node, season
	}
	return best, bestSeason >= 0
}

func watchOrderEntryByID(record watchorder.WatchOrderRecord, mediaID uint64) (watchorder.WatchOrderStoredEntry, bool) {
	index, found := record.WatchOrderEntryIndex(mediaID)
	if !found {
		return watchorder.WatchOrderStoredEntry{}, false
	}
	return watchorder.WatchOrderEntryWithOverrides(record, record.Items[index]), true
}

func watchOrderEntryExplicitlyLinkedTo(record watchorder.WatchOrderRecord, itemID string,
	byID map[string]core.MediaItem, media []core.MediaItem,
) (watchorder.WatchOrderStoredEntry, bool) {
	for _, stored := range record.Items {
		entry := watchorder.WatchOrderEntryWithOverrides(record, stored)
		linked, ok := watchorder.WatchOrderEntryExplicitLink(record, entry, byID, media)
		if ok && strings.EqualFold(linked.ID, itemID) {
			return entry, true
		}
	}
	return watchorder.WatchOrderStoredEntry{}, false
}
