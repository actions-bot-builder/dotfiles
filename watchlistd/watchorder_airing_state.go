// Persists a watch-order refresh: the merged timeline, the repaired item
// state, and the airing status written back to linked items.

package watchlist

import (
	"context"
	"errors"
	"fmt"
	"log/slog"
	"strings"
	"time"

	"github.com/samber/lo"
)

// applyAiringStatus derives "Airing" from AniList's current season; provider
// status alone cannot distinguish active releases from a hiatus.
func applyAiringStatus(item *MediaItem, record WatchOrderRecord) bool {
	if item == nil {
		return false
	}
	_, airing := LatestAiringSeason(record)
	if airing {
		if item.hasStatus(mediaStatusAiring) {
			return false
		}
		item.Status = lo.ToPtr(string(mediaStatusAiring))
		return true
	}
	// The season ended: only a status this check wrote itself is downgraded.
	// A provider's "Ended" is the provider's call to make. A graph that came
	// back without the airing row costs one pass of "Running"; the record holds
	// no signal that tells that apart from a season that finished, so it stands.
	if item.hasStatus(mediaStatusAiring) {
		item.Status = lo.ToPtr(string(mediaStatusRunning))
		return true
	}
	return false
}

// Persist status and LastAirDate in the journal so watch-order-owned items retain
// airing state across restarts; the save also refreshes peers' metadata sidecars.
// `before` is the item as read before the check ran: only the fields this pass
// changed are written, so another writer's status update survives.
func persistAiringState(before, refreshed MediaItem) error {
	return updateItemWatchOrderState(refreshed.ID, func(current *MediaItem) {
		mergeWatchOrderRefreshState(current, before, refreshed)
	})
}

// storeMergedWatchOrder merges the walk under the storage lock, so client edits
// made during the request survive, and records the per-machine check stamp.
func storeMergedWatchOrder(ctx context.Context, baseDir string, timeline AnimeWatchOrderTimeline,
	target watchOrderMergeTarget, orders map[string]WatchOrderRecord,
	checkedKey string) (WatchOrderRecord, []WatchOrderStoredEntry, error) {
	merge, err := mergeWatchOrderUnderLock(ctx, baseDir, timeline, target)
	if err != nil {
		return WatchOrderRecord{}, nil, err
	}
	newKey := recordKey(merge.record)
	if merge.previousKey != "" && !strings.EqualFold(merge.previousKey, newKey) {
		delete(orders, merge.previousKey)
	}
	orders[newKey] = merge.record
	RecordAnimeWatchOrderChecked(checkedKey, target.now)
	return merge.record, merge.newMainEntries, nil
}

// AniList knows the whole franchise; TVMaze usually sees one season, so the
// stored count, the premiere pin and the new-row flags all come from the walk.
func applyWatchOrderFranchiseState(item *MediaItem, record WatchOrderRecord,
	timeline AnimeWatchOrderTimeline, newMainEntries []WatchOrderStoredEntry, today string) (changed bool, hasNewMainRow bool) {
	seasons := BuildWatchOrderSeasons(record)
	if timeline.SkippedEdges > 0 {
		// A season AniList no longer serves is not a season that never existed, so
		// the stored count and premiere pin stay until a complete graph arrives.
		slog.Warn("Watchlist: keeping the stored season count, AniList skipped franchise edges",
			"anime", item.Title, "skipped_edges", timeline.SkippedEdges)
	} else {
		changed = reconcilePremiereState(item, seasons)
		if applyFranchiseSeasonCount(item, seasons) {
			changed = true
		}
	}

	hasNewMainRow = len(newMainEntries) > 0
	if hasNewMainRow {
		slog.Info("Watchlist: Detected new main storyline anime entries",
			"anime", item.Title, "count", len(newMainEntries))
		if markMainShowAsNew(item, newMainEntries, seasons, today) {
			changed = true
		}
	}
	return changed, hasNewMainRow
}

// Mutate the stored copy under the lock, and only the fields this refresh
// changed: the user may have edited the season count or watched an episode
// while the AniList request was in flight.
func persistWatchOrderRefresh(ctx context.Context, item *MediaItem, before MediaItem) error {
	if err := checkMasterPublication(ctx); err != nil {
		return err
	}
	if err := updateItemWatchOrderState(item.ID, func(current *MediaItem) {
		mergeWatchOrderRefreshState(current, before, *item)
	}); err != nil {
		return fmt.Errorf("persist season premiere state for %s: %w", item.ID, err)
	}
	return nil
}

func sanitizeWatchOrderNewFlags(record *WatchOrderRecord, markedAt time.Time) bool {
	changed := false
	for i := range record.Items {
		if record.Items[i].IsNew && !entryIsNewAfterMark(record.Items[i].ToNode(), markedAt) {
			record.Items[i].IsNew = false
			changed = true
		}
	}
	return changed
}

type watchOrderMergeTarget struct {
	itemID      string
	alID        uint64
	searchTitle string
	markedAt    time.Time
	now         time.Time
}

type watchOrderMergeResult struct {
	record         WatchOrderRecord
	newMainEntries []WatchOrderStoredEntry
	previousKey    string
}

// Rereading the file under the lock keeps edits the client made while AniList
// was answering; a merge that changes nothing leaves the file untouched.
func mergeWatchOrderUnderLock(ctx context.Context, baseDir string, timeline AnimeWatchOrderTimeline,
	target watchOrderMergeTarget) (watchOrderMergeResult, error) {
	var result watchOrderMergeResult
	if err := checkMasterPublication(ctx); err != nil {
		return result, err
	}
	unlock, err := lockWatchOrders(baseDir)
	if err != nil {
		return result, err
	}
	defer unlock()
	watchOrderFileMu.Lock()
	defer watchOrderFileMu.Unlock()

	orders, err := loadWatchOrdersLocked(baseDir)
	if err != nil {
		return result, err
	}
	base := WatchOrderRecord{}
	currentKey := ""
	if fresh, key, ok := FindWatchOrderRecord(orders, target.itemID, target.alID, target.searchTitle); ok {
		currentKey = key
		if repaired, unrelated := watchOrderRecordForTitle(fresh, target.searchTitle); !unrelated {
			base = repaired
		}
	}
	merged, added := MergeWatchOrderTimeline(timeline, base, target.markedAt)
	merged.Title = target.searchTitle
	merged.WatchlistID = target.itemID
	contentChanged := !watchOrderContentEqual(base, merged)
	if contentChanged {
		merged.LastCheckedAt = &target.now
	} else {
		merged.LastCheckedAt = base.LastCheckedAt
	}

	newKey := recordKey(merged)
	if occupant, exists := orders[newKey]; exists && occupant.WatchlistID != "" &&
		!strings.EqualFold(strings.TrimSpace(occupant.WatchlistID), target.itemID) {
		return result, errors.New("watch order key belongs to another item")
	}
	keyChanged := currentKey != "" && !strings.EqualFold(currentKey, newKey)
	if keyChanged {
		delete(orders, currentKey)
	}
	result = watchOrderMergeResult{record: merged, newMainEntries: added, previousKey: currentKey}
	if !keyChanged && !contentChanged {
		return result, nil
	}
	orders[newKey] = merged
	if err := checkLocalMasterPublication(ctx); err != nil {
		return result, err
	}
	return result, saveWatchOrdersLocked(baseDir, orders)
}

func newlyFlaggedWatchOrderEntries(before, after []WatchOrderStoredEntry) []WatchOrderStoredEntry {
	wasNew := make(map[FlexUint64]bool, len(before))
	for _, entry := range before {
		if entry.IsNew {
			wasNew[entry.ID] = true
		}
	}
	var added []WatchOrderStoredEntry
	for _, entry := range after {
		if entry.IsNew && !wasNew[entry.ID] {
			added = append(added, entry)
		}
	}
	return added
}

func repairWatchOrderItemState(item *MediaItem, record WatchOrderRecord) bool {
	if item == nil || len(record.Items) == 0 {
		return false
	}
	seasons := BuildWatchOrderSeasons(record)
	changed := reconcilePremiereState(item, seasons)
	if applyFranchiseSeasonCount(item, seasons) {
		changed = true
	}
	return changed
}
