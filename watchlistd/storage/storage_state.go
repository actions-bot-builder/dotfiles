// Ignored-id state read from and written to the event store.

package storage

import (
	"context"
	"log/slog"

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
)

// Only read what read needs and copy it out; see JSONLStore.ViewState.
func ViewEventState(read func(core.WatchlistState, string)) error {
	store := core.CurrentEventStore()
	if store == nil {
		return ErrEventStoreNotConfigured
	}
	return store.ViewState(context.Background(), read)
}

func loadIgnoredLocked() []string {
	var ids []string
	if err := ViewEventState(func(state core.WatchlistState, _ string) {
		ids = core.SortedIDs(state.Ignored)
	}); err != nil {
		slog.Error("Failed to load ignored watchlist state", "error", err)
		return []string{}
	}
	return ids
}

func LoadIgnored() []string {
	ids := core.WithStorageLock(loadIgnoredLocked)
	if ids == nil {
		return []string{}
	}
	return ids
}

func saveIgnoredLocked(ids []string) error {
	// Copy out of the read view: appending below takes the store lock again.
	existing := make(map[string]struct{})
	if err := ViewEventState(func(state core.WatchlistState, _ string) {
		for id := range state.Ignored {
			existing[id] = struct{}{}
		}
	}); err != nil {
		return err
	}
	wanted := make(map[string]struct{}, len(ids))
	for _, id := range ids {
		if id = core.CleanID(id); id != "" {
			wanted[id] = struct{}{}
		}
	}
	for id := range existing {
		if _, keep := wanted[id]; !keep {
			if err := appendWatchlistEvent(core.EventIgnoredRemove, id, nil); err != nil {
				return err
			}
		}
	}
	for id := range wanted {
		if _, exists := existing[id]; !exists {
			if err := appendWatchlistEvent(core.EventIgnoredAdd, id, nil); err != nil {
				return err
			}
		}
	}
	return nil
}
