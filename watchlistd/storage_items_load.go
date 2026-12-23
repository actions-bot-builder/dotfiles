// Item reads: the collection, the metadata-only projection, one item, trash, and cache cleanup.

package watchlist

import (
	"context"
	"fmt"
	"log/slog"
	"runtime"
	"runtime/debug"
	"slices"
	"strings"
)

func LoadItems() []MediaItem {
	items, err := LoadItemsWithError()
	if err != nil {
		slog.Error("Failed to load watchlist items", "error", err)
		return nil
	}
	return items
}

func LoadItemsWithError() ([]MediaItem, error) {
	return withStorageLockErr(loadItemsLocked)
}

func loadItemsLocked() ([]MediaItem, error) {
	var items []MediaItem
	if err := viewEventState(func(state WatchlistState, _ string) {
		items = make([]MediaItem, 0, len(state.Items))
		for _, item := range state.Items {

			items = append(items, cloneMediaItem(item))
		}
	}); err != nil {
		return nil, err
	}
	slices.SortFunc(items, func(left, right MediaItem) int { return strings.Compare(left.ID, right.ID) })
	return items, nil
}

// loadAnimeWatchOrderScanItems returns only the fields used to select anime
// watch-order work. It avoids copying descriptions, notes, provider metadata,
// and every trashed item during a periodic scan.
func loadAnimeWatchOrderScanItems() []MediaItem {
	return withStorageLock(func() []MediaItem {
		var items []MediaItem
		if err := viewEventState(func(state WatchlistState, _ string) {
			items = make([]MediaItem, 0, len(state.Items))
			for _, item := range state.Items {
				items = append(items, MediaItem{
					ID:        item.ID,
					Type:      item.Type,
					Title:     item.Title,
					IsDeleted: clonePointer(item.IsDeleted),
					IsIgnored: clonePointer(item.IsIgnored),
					Tags:      cloneStringSlice(item.Tags),
				})
			}
		}); err != nil {
			slog.Error("Failed to load anime watch-order candidates", "error", err)
			return nil
		}
		slices.SortFunc(items, func(left, right MediaItem) int { return strings.Compare(left.ID, right.ID) })
		return items
	})
}

// LoadItemsMetadata drops heavy text fields, enough for scans and calendars.
func LoadItemsMetadata() []MediaItem {
	return loadItemsMetadata(false)
}

// loadItemsForRatingRefresh retains tags while dropping the larger text fields:
// anime ratings need the local ANIME marker, and the general metadata projection
// intentionally omits tag slices for its frequent list and calendar scans.
func loadItemsForRatingRefresh() []MediaItem {
	return loadItemsMetadata(true)
}

func loadItemsMetadata(keepTags bool) []MediaItem {
	return withStorageLock(func() []MediaItem {
		var items []MediaItem
		if err := viewEventState(func(state WatchlistState, _ string) {
			items = make([]MediaItem, 0, len(state.Items))
			for _, item := range state.Items {
				// Drop fields each projection does not use before cloning. The
				// ratings sweep opts into Tags because it reads the local ANIME marker.
				item.Notes = nil
				item.Synopsis = nil
				if !keepTags {
					item.Tags = nil
				}
				item.Genres = nil
				items = append(items, cloneMediaItem(item))
			}
		}); err != nil {
			slog.Error("Failed to load watchlist metadata", "error", err)
			return nil
		}
		slices.SortFunc(items, func(left, right MediaItem) int { return strings.Compare(left.ID, right.ID) })
		return items
	})
}

// forcedCollectionFloor keeps the manual collection off an idle daemon. Below
// it there is nothing to give back, and the runtime's own pacing is cheaper than
// a stop-the-world collection every ten minutes.
const forcedCollectionFloor = 96 << 20

func needsForcedCollection(heapAlloc uint64) bool {
	return heapAlloc >= forcedCollectionFloor
}

func heapAllocBytes() uint64 {
	var stats runtime.MemStats
	runtime.ReadMemStats(&stats)
	return stats.HeapAlloc
}

func CleanupMemory() {
	CloseIdleConnections()
	pruneExpiredLocalPathCache()
	if !needsForcedCollection(heapAllocBytes()) {
		return
	}
	// FreeOSMemory collects before it returns pages, so a separate runtime.GC()
	// only added a second stop-the-world pause to every call.
	debug.FreeOSMemory()
}

// Like loadItemsLocked, the copies are deep: a trash item handed back by value
// still shares its pointer fields with the cached state, so a caller that wrote
// through them would race every reader.
func loadTrashLocked() ([]MediaItem, error) {
	var items []MediaItem
	if err := viewEventState(func(state WatchlistState, _ string) {
		items = make([]MediaItem, 0, len(state.Trash))
		for _, item := range state.Trash {
			items = append(items, cloneMediaItem(item))
		}
	}); err != nil {
		return nil, err
	}
	slices.SortFunc(items, func(left, right MediaItem) int { return strings.Compare(left.ID, right.ID) })
	return items, nil
}

func LoadTrash() []MediaItem {
	return withStorageLock(func() []MediaItem {
		items, err := loadTrashLocked()
		if err != nil {
			slog.Error("Failed to load watchlist trash", "error", err)
			return nil
		}
		return items
	})
}

func getItemLockedWithError(cid string) (*MediaItem, error) {
	store := currentEventStore()
	if store == nil {
		return nil, errEventStoreNotConfigured
	}
	item, exists, err := store.LoadItem(context.Background(), cid)
	if err != nil {
		return nil, fmt.Errorf("load watchlist item %q: %w", cid, err)
	}
	if !exists {
		return nil, nil
	}
	return item, nil
}

func getItemLocked(cid string) *MediaItem {
	item, err := getItemLockedWithError(cid)
	if err != nil {
		slog.Error("Failed to load watchlist item", "id", cid, "error", err)
		return nil
	}
	return item
}

func GetItem(id string) *MediaItem {
	return withStorageLock(func() *MediaItem { return getItemLocked(cleanID(id)) })
}
