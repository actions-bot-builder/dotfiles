// Item reads: the collection, the metadata-only projection, one item, trash, and cache cleanup.

package storage

import (
	"context"
	"fmt"
	"log/slog"
	"runtime"
	"slices"
	"strings"

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
)

func LoadItems() []core.MediaItem {
	items, err := LoadItemsWithError()
	if err != nil {
		slog.Error("Failed to load watchlist items", "error", err)
		return nil
	}
	return items
}

func LoadItemsWithError() ([]core.MediaItem, error) {
	return core.WithStorageLockErr(LoadItemsLocked)
}

func LoadItemsLocked() ([]core.MediaItem, error) {
	var items []core.MediaItem
	if err := ViewEventState(func(state core.WatchlistState, _ string) {
		items = make([]core.MediaItem, 0, len(state.Items))
		for _, item := range state.Items {

			items = append(items, core.CloneMediaItem(item))
		}
	}); err != nil {
		return nil, err
	}
	slices.SortFunc(items, func(left, right core.MediaItem) int { return strings.Compare(left.ID, right.ID) })
	return items, nil
}

// loadAnimeWatchOrderScanItems returns only the fields used to select anime
// watch-order work. It avoids copying descriptions, notes, provider metadata,
// and every trashed item during a periodic scan.
func LoadAnimeWatchOrderScanItems() []core.MediaItem {
	return core.WithStorageLock(func() []core.MediaItem {
		var items []core.MediaItem
		if err := ViewEventState(func(state core.WatchlistState, _ string) {
			items = make([]core.MediaItem, 0, len(state.Items))
			for _, item := range state.Items {
				items = append(items, core.MediaItem{
					ID:        item.ID,
					Type:      item.Type,
					Title:     item.Title,
					IsDeleted: core.ClonePointer(item.IsDeleted),
					IsIgnored: core.ClonePointer(item.IsIgnored),
					Tags:      core.CloneStringSlice(item.Tags),
				})
			}
		}); err != nil {
			slog.Error("Failed to load anime watch-order candidates", "error", err)
			return nil
		}
		slices.SortFunc(items, func(left, right core.MediaItem) int { return strings.Compare(left.ID, right.ID) })
		return items
	})
}

// LoadItemsMetadata drops heavy text fields, enough for scans and calendars.
func LoadItemsMetadata() []core.MediaItem {
	return loadItemsMetadata(false)
}

// loadItemsForRatingRefresh retains tags while dropping the larger text fields:
// anime ratings need the local ANIME marker, and the general metadata projection
// intentionally omits tag slices for its frequent list and calendar scans.
func LoadItemsForRatingRefresh() []core.MediaItem {
	return loadItemsMetadata(true)
}

func loadItemsMetadata(keepTags bool) []core.MediaItem {
	return core.WithStorageLock(func() []core.MediaItem {
		var items []core.MediaItem
		if err := ViewEventState(func(state core.WatchlistState, _ string) {
			items = make([]core.MediaItem, 0, len(state.Items))
			for _, item := range state.Items {
				// Drop fields each projection does not use before cloning. The
				// ratings sweep opts into Tags because it reads the local ANIME marker.
				item.Notes = nil
				item.Synopsis = nil
				if !keepTags {
					item.Tags = nil
				}
				item.Genres = nil
				items = append(items, core.CloneMediaItem(item))
			}
		}); err != nil {
			slog.Error("Failed to load watchlist metadata", "error", err)
			return nil
		}
		slices.SortFunc(items, func(left, right core.MediaItem) int { return strings.Compare(left.ID, right.ID) })
		return items
	})
}

// forcedCollectionFloor keeps the manual collection off an idle daemon. Below
// it there is nothing to give back, and the runtime's own pacing is cheaper than
// a stop-the-world collection every ten minutes.
const ForcedCollectionFloor = 96 << 20

func NeedsForcedCollection(heapAlloc uint64) bool {
	return heapAlloc >= ForcedCollectionFloor
}

func HeapAllocBytes() uint64 {
	var stats runtime.MemStats
	runtime.ReadMemStats(&stats)
	return stats.HeapAlloc
}

// Like loadItemsLocked, the copies are deep: a trash item handed back by value
// still shares its pointer fields with the cached state, so a caller that wrote
// through them would race every reader.
func loadTrashLocked() ([]core.MediaItem, error) {
	var items []core.MediaItem
	if err := ViewEventState(func(state core.WatchlistState, _ string) {
		items = make([]core.MediaItem, 0, len(state.Trash))
		for _, item := range state.Trash {
			items = append(items, core.CloneMediaItem(item))
		}
	}); err != nil {
		return nil, err
	}
	slices.SortFunc(items, func(left, right core.MediaItem) int { return strings.Compare(left.ID, right.ID) })
	return items, nil
}

func LoadTrash() []core.MediaItem {
	return core.WithStorageLock(func() []core.MediaItem {
		items, err := loadTrashLocked()
		if err != nil {
			slog.Error("Failed to load watchlist trash", "error", err)
			return nil
		}
		return items
	})
}

func getItemLockedWithError(cid string) (*core.MediaItem, error) {
	store := core.CurrentEventStore()
	if store == nil {
		return nil, ErrEventStoreNotConfigured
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

func getItemLocked(cid string) *core.MediaItem {
	item, err := getItemLockedWithError(cid)
	if err != nil {
		slog.Error("Failed to load watchlist item", "id", cid, "error", err)
		return nil
	}
	return item
}

func GetItem(id string) *core.MediaItem {
	return core.WithStorageLock(func() *core.MediaItem { return getItemLocked(core.CleanID(id)) })
}
