// Ignored-id state read from and written to the event store.

package watchlist

import (
	"context"
	"log/slog"
)

// Only read what read needs and copy it out; see JSONLStore.ViewState.
func viewEventState(read func(WatchlistState, string)) error {
	store := currentEventStore()
	if store == nil {
		return errEventStoreNotConfigured
	}
	return store.ViewState(context.Background(), read)
}

func loadIgnoredLocked() []string {
	var ids []string
	if err := viewEventState(func(state WatchlistState, _ string) {
		ids = sortedIDs(state.Ignored)
	}); err != nil {
		slog.Error("Failed to load ignored watchlist state", "error", err)
		return []string{}
	}
	return ids
}

func LoadIgnored() []string {
	ids := withStorageLock(loadIgnoredLocked)
	if ids == nil {
		return []string{}
	}
	return ids
}

func saveIgnoredLocked(ids []string) error {
	// Copy out of the read view: appending below takes the store lock again.
	existing := make(map[string]struct{})
	if err := viewEventState(func(state WatchlistState, _ string) {
		for id := range state.Ignored {
			existing[id] = struct{}{}
		}
	}); err != nil {
		return err
	}
	wanted := make(map[string]struct{}, len(ids))
	for _, id := range ids {
		if id = cleanID(id); id != "" {
			wanted[id] = struct{}{}
		}
	}
	for id := range existing {
		if _, keep := wanted[id]; !keep {
			if err := appendWatchlistEvent(EventIgnoredRemove, id, nil); err != nil {
				return err
			}
		}
	}
	for id := range wanted {
		if _, exists := existing[id]; !exists {
			if err := appendWatchlistEvent(EventIgnoredAdd, id, nil); err != nil {
				return err
			}
		}
	}
	return nil
}
