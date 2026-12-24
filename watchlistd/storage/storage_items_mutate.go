// Item save, delete, purge and restore.

package storage

import (
	"context"
	"errors"
	"fmt"
	"log/slog"

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
)

func SaveItem(item core.MediaItem) {
	core.DoWithStorageLock(func() {
		if !PrepareItemMutationLocked(item.ID) {
			return
		}
		if err := saveItemLocked(item); err != nil {
			slog.Error("Failed to save item", "id", item.ID, "error", err)
		}
	})
}

func SaveItemForRefresh(item core.MediaItem) error {
	_, err := core.WithStorageLockErr(func() (struct{}, error) {
		cid := core.CleanID(item.ID)
		if !PrepareItemMutationLocked(cid) {
			return struct{}{}, errors.New("could not recover the pending edit before writing")
		}
		current, err := getItemLockedWithError(cid)
		if err != nil {
			return struct{}{}, err
		}
		if current == nil {
			return struct{}{}, fmt.Errorf("item %s no longer exists", cid)
		}
		current.Synopsis = core.ClonePointer(item.Synopsis)
		if item.Genres != nil {
			current.Genres = core.CloneStringSlice(item.Genres)
		}
		// Merged into the freshly read tags: user edits and suppressions win.
		if merged := MergeGenreTags(current.Tags, current.Genres, core.GenreTagOverrides(cid)); !core.EqualTagSlices(current.Tags, merged) {
			current.Tags = merged
		}
		if err := saveItemLocked(*current); err != nil {
			return struct{}{}, err
		}
		// The derived sidecar carries both fields; the journal alone would be reverted.
		if derivedMetadataTracked(*current) {
			if err := syncDerivedMetadataLocked(*current); err != nil {
				return struct{}{}, err
			}
		}
		return struct{}{}, nil
	})
	return err
}

func deleteItemIfExistsLocked(cid string) (deleted bool, ok bool) {
	if core.CurrentEventStore() == nil {
		slog.Error("Watchlist event store is not configured")
		return false, false
	}
	if !PrepareItemMutationLocked(cid) {
		return false, false
	}
	item, err := getItemLockedWithError(cid)
	if err != nil {
		slog.Error("Failed to load item before deletion", "id", cid, "error", err)
		return false, false
	}
	if item == nil {
		return false, true
	}
	if err := appendWatchlistEvent(core.EventItemDeleted, cid, nil); err != nil {
		slog.Error("Failed to append item deletion event", "id", cid, "error", err)
		return false, false
	}
	return true, true
}

func DeleteItem(id string) bool {
	_, ok := DeleteItemIfExists(id)
	return ok
}

func DeleteItemIfExists(id string) (deleted bool, ok bool) {
	return core.WithStorageLock2(func() (bool, bool) { return deleteItemIfExistsLocked(core.CleanID(id)) })
}

// restoreItemLocked returns nil, nil when the id is not in the trash; only a
// storage failure is an error, so callers can tell "gone" from "not saved yet".
func restoreItemLocked(cid string) (*core.MediaItem, error) {
	if !PrepareItemMutationLocked(cid) {
		return nil, errors.New("could not recover the pending edit before writing")
	}
	store := core.CurrentEventStore()
	if store == nil {
		return nil, ErrEventStoreNotConfigured
	}
	item, exists, err := store.LoadTrashItem(context.Background(), cid)
	if err != nil {
		return nil, fmt.Errorf("load trashed item: %w", err)
	}
	if !exists {
		return nil, nil
	}
	if item == nil {
		return nil, fmt.Errorf("load trashed item %q: store returned no item", cid)
	}
	return restoreEventBackedItem(cid, item)
}

func restoreEventBackedItem(cid string, item *core.MediaItem) (*core.MediaItem, error) {
	if item == nil {
		return nil, fmt.Errorf("restore item %q: no trashed item is available", cid)
	}
	if err := appendWatchlistEvent(core.EventItemRestored, cid, nil); err != nil {
		return nil, err
	}
	restored := core.CloneMediaItem(*item)
	restored.IsDeleted = nil
	return &restored, nil
}

func RestoreItem(id string) (*core.MediaItem, error) {
	return core.WithStorageLockErr(func() (*core.MediaItem, error) { return restoreItemLocked(core.CleanID(id)) })
}
