// Picks the airing entry of a franchise and runs the refresh checks that use
// it.

package watchorder

import (
	"context"
	"fmt"
	"log/slog"
	"strconv"
	"strings"
	"time"

	"github.com/actions-bot-builder/dotfiles/watchlistd/anilist"
	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	"github.com/samber/lo"
)

func LatestAiringEntry(record WatchOrderRecord) (WatchOrderNode, bool) {
	return LatestAiringByFormat(record, func(node WatchOrderNode) bool { return node.IsVideoFormat() })
}

func LatestAiringByFormat(record WatchOrderRecord, allow func(WatchOrderNode) bool) (WatchOrderNode, bool) {
	today := time.Now().UTC().Format(time.DateOnly)
	var best WatchOrderNode
	found := false
	bestSeason := -1
	for _, entry := range record.Items {
		if WatchOrderEntryIgnored(record, entry) {
			continue
		}
		node := entry.ToNode()
		if !allow(node) || node.Status != anilist.MediaStatusReleasing {
			continue
		}
		if start := strings.TrimSpace(node.StartDate); start != "" && start > today {
			continue
		}
		season, pinned := WatchOrderSeasonOverride(record, entry)
		if !pinned {
			season = int(ParseSeasonNumber(node.DisplayTitle()))
		}
		// The highest season wins; within one season the newest start date wins.
		losesToBest := season < bestSeason ||
			(season == bestSeason && node.StartDate <= best.StartDate)
		if found && losesToBest {
			continue
		}
		best = node
		bestSeason = season
		found = true
	}
	return best, found
}

// A film or OVA is a release of its own, not "the show still airing".
func IsSeriesSeasonFormat(format anilist.MediaFormat) bool {
	switch format {
	case anilist.MediaFormatTv, anilist.MediaFormatTvShort, anilist.MediaFormatOna:
		return true
	}
	return false
}

func LatestAiringSeason(record WatchOrderRecord) (WatchOrderNode, bool) {
	return LatestAiringByFormat(record, func(node WatchOrderNode) bool { return IsSeriesSeasonFormat(node.Format) })
}

func CheckLatestSeasonEpisodes(ctx context.Context, baseDir string, client *AniListClient,
	item *core.MediaItem) (bool, error) {
	return checkLatestSeasonEpisodes(ctx, baseDir, client, item, nil)
}

// Reuses a batch snapshot; callers update it after writes.
func checkLatestSeasonEpisodes(ctx context.Context, baseDir string, client *AniListClient,
	item *core.MediaItem, orders map[string]WatchOrderRecord) (bool, error) {
	if client == nil || item == nil {
		return false, nil
	}
	before := core.CloneMediaItem(*item)
	if orders == nil {
		var err error
		orders, err = LoadWatchOrders(baseDir)
		if err != nil {
			return false, err
		}
	}
	record, found := watchOrderForItem(orders, *item)
	if !found {
		return false, nil
	}
	// The stored record already says whether a season is on the air, which is
	// the only thing that tells "Airing" from a provider's "Running".
	changed := applyAiringStatus(item, record)
	persist := func() (bool, error) {
		if !changed {
			return false, nil
		}
		if err := core.CheckMasterPublication(ctx); err != nil {
			return false, err
		}
		if err := persistAiringState(before, *item); err != nil {
			return false, err
		}
		return true, nil
	}
	node, airing := LatestAiringEntry(record)
	last, hasCheck := core.GetAnimeEpisodesChecked(item.ID)
	checkedRecently := hasCheck && time.Since(last) < AnimeEpisodesCheckInterval
	if !airing || checkedRecently {
		return persist()
	}

	schedule, err := client.FetchAiringSchedule(ctx, node.ID, node.DisplayTitle())
	if err != nil {
		return changed, err
	}
	// Record the check even without a usable answer: the next pass is 3 days away
	// either way, and a broken title must not stall the titles after it. The stamp
	// is only written after the pass persisted: a refused publication must leave
	// the title eligible, or the air date it found is dropped for the interval.
	if schedule == nil || schedule.LastAired == nil {
		saved, err := persist()
		if err != nil {
			return false, err
		}
		core.RecordAnimeEpisodesChecked(item.ID, time.Now().UTC())
		return saved, nil
	}

	airedDate := time.Unix(schedule.LastAired.AiringAt, 0).UTC().Format(time.DateOnly)
	if item.LastAirDate == nil || *item.LastAirDate < airedDate {
		item.LastAirDate = lo.ToPtr(airedDate)
		changed = true
	}
	saved, err := persist()
	if err != nil || !saved {
		return false, err
	}
	core.RecordAnimeEpisodesChecked(item.ID, time.Now().UTC())
	slog.Info("Watchlist: AniList has newer episodes",
		"title", item.Title, "season", node.DisplayTitle(),
		"episode", schedule.LastAired.Episode, "air_date", airedDate)
	return true, nil
}

// TVMaze must not replace a count the watch order already owns.
func WatchOrderOwnsSeasonCount(item core.MediaItem) bool {
	orders, err := LoadWatchOrders(core.GetBaseDir())
	if err != nil {
		return false
	}
	return watchOrderOwnsSeasonCountIn(orders, item)
}

// WatchOrderOwnedSeasons answers the same question for many items from one read
// of watch_orders.json, which is why the loop does not call the predicate above.
func WatchOrderOwnedSeasons(baseDir string) func(core.MediaItem) bool {
	orders, err := LoadWatchOrders(baseDir)
	if err != nil {
		slog.Warn("Watchlist: could not read watch orders for season ownership",
			"error", err)
		return func(core.MediaItem) bool { return false }
	}
	if len(orders) == 0 {
		return func(core.MediaItem) bool { return false }
	}
	return func(item core.MediaItem) bool { return watchOrderOwnsSeasonCountIn(orders, item) }
}

func watchOrderOwnsSeasonCountIn(orders map[string]WatchOrderRecord, item core.MediaItem) bool {
	if !item.IsTV() {
		return false
	}
	record, found := watchOrderForItem(orders, item)
	if !found {
		return false
	}
	return BuildWatchOrderSeasons(record).Count > 0
}

func CheckAnimeWatchOrder(ctx context.Context, baseDir string, client *AniListClient, item *core.MediaItem, force bool) (bool, bool, error) {
	return CheckAnimeWatchOrderWithOrders(ctx, baseDir, client, item, force, nil)
}

// The locked merge below rereads the file, so client edits stay authoritative.
func CheckAnimeWatchOrderWithOrders(ctx context.Context, baseDir string, client *AniListClient,
	item *core.MediaItem, force bool, orders map[string]WatchOrderRecord) (bool, bool, error) {
	if client == nil || item == nil {
		return false, false, nil
	}
	// The copy the request started from: the item fields below are derived from a
	// graph that can come back partial, and the client may edit the stored item
	// while AniList is answering.
	before := core.CloneMediaItem(*item)

	if orders == nil {
		var err error
		orders, err = LoadWatchOrders(baseDir)
		if err != nil {
			return false, false, err
		}
	}

	now := time.Now().UTC()
	lookup := ResolveWatchOrderLookup(item, orders)

	if !force {
		skipped, repaired := watchOrderRefreshSkipped(item, lookup, now)
		if repaired {
			if err := PersistWatchOrderRefresh(ctx, item, before); err != nil {
				return false, false, fmt.Errorf("persist watch order repair for %s: %w", item.ID, err)
			}
		}
		if skipped {
			return false, false, nil
		}
	}

	timeline, err := client.FetchWatchOrderGraph(ctx, lookup.graphAniListID(), lookup.searchTitle)
	if err != nil {
		return false, false, err
	}
	if timeline == nil {
		return false, false, nil
	}

	// Merge under lock so client edits made during the request are preserved.
	mergedRecord, newMainEntries, err := storeMergedWatchOrder(ctx, baseDir, *timeline, watchOrderMergeTarget{
		itemID: item.ID, alID: lookup.parsedAlID, searchTitle: lookup.searchTitle,
		markedAt: LastWatchedMarkedAt(item), now: now,
	}, orders, lookup.Key)
	if err != nil {
		return false, false, err
	}

	if allNew := newlyFlaggedWatchOrderEntries(lookup.record.Items, mergedRecord.Items); len(allNew) > 0 {
		slog.Debug("Watchlist: Detected new watch order entries",
			"anime", item.Title, "new_total", len(allNew), "new_main", len(newMainEntries))
	}

	today := now.Format(time.DateOnly)
	stateChanged, hasNewMainRow := applyWatchOrderFranchiseState(item, mergedRecord, *timeline, newMainEntries, today)

	premiere := ApplyTrackedSeasonPremiere(item, mergedRecord, today)
	if premiere {
		slog.Info("Watchlist: tracked season started airing", "title", item.Title,
			"season", lo.FromPtr(item.PremiereStartedSeason),
			"premiere", lo.FromPtr(item.PremiereStartedDate))
	}
	armed := ArmUpcomingRelease(item, mergedRecord, today)
	if premiere || armed || stateChanged {
		if err := PersistWatchOrderRefresh(ctx, item, before); err != nil {
			return false, false, err
		}
	}

	return true, hasNewMainRow, nil
}

type watchOrderLookup struct {
	record      WatchOrderRecord
	searchTitle string
	Key         string
	parsedAlID  uint64
	Found       bool
	unrelated   bool
}

func ResolveWatchOrderLookup(item *core.MediaItem, orders map[string]WatchOrderRecord) watchOrderLookup {
	parsedAlID := WatchOrderAniListID(item.ID)
	record, _, found := FindWatchOrderRecord(orders, item.ID, parsedAlID, item.Title)

	searchTitle := record.Title
	if strings.TrimSpace(searchTitle) == "" {
		searchTitle = item.Title
	}

	// Drop a record for another show; the refresh resolves the title from scratch.
	record, unrelated := WatchOrderRecordForTitle(record, searchTitle)
	if unrelated {
		slog.Warn("Watchlist: dropping a watch order that belongs to another show",
			"title", item.Title, "stored_title", record.Title)
	}

	return watchOrderLookup{
		record:      record,
		searchTitle: searchTitle,
		Key:         WatchOrderLookupKey(item.ID, searchTitle),
		parsedAlID:  parsedAlID,
		Found:       found,
		unrelated:   unrelated,
	}
}

// An id the record already resolved beats re-parsing one out of the item id.
func (lookup watchOrderLookup) graphAniListID() uint64 {
	if id := uint64(lookup.record.AniListID); id != 0 {
		return id
	}
	return lookup.parsedAlID
}

// watchOrderRefreshSkipped reports whether the per-machine check interval still
// covers this item. `repaired` says the item gained state an older build never
// derived, which the caller still has to publish and persist.
func watchOrderRefreshSkipped(item *core.MediaItem, lookup watchOrderLookup, now time.Time) (skipped bool, repaired bool) {
	// last_checked_at is per machine and only moves when the record changes.
	stamp, hasStamp := core.GetAnimeWatchOrderChecked(lookup.Key)
	if lookup.Found && !lookup.unrelated && lookup.record.LastCheckedAt != nil &&
		lookup.record.LastCheckedAt.After(stamp) {
		stamp, hasStamp = *lookup.record.LastCheckedAt, true
	}
	if !hasStamp || now.Sub(stamp) >= AnimeWatchOrderCheckInterval {
		return false, false
	}
	// An older build's count or premiere still needs the season layout.
	repaired = lookup.Found && !lookup.unrelated && RepairWatchOrderItemState(item, lookup.record)
	return true, repaired
}

func WatchOrderAniListID(itemID string) uint64 {
	if !strings.HasPrefix(itemID, core.ProviderPrefixAniList) {
		return 0
	}
	trimmed := itemID
	for _, prefix := range []string{
		core.ProviderPrefixAniListAnime,
		core.ProviderPrefixAniListManga,
		core.ProviderPrefixAniListNovel,
		core.ProviderPrefixAniList,
	} {
		if after, ok := strings.CutPrefix(trimmed, prefix); ok {
			trimmed = after
			break
		}
	}
	id, err := strconv.ParseUint(trimmed, 10, 64)
	if err != nil {
		return 0
	}
	return id
}
