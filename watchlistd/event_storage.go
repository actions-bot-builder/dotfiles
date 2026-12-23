// Appends watchlist events and reports whether a failed append may have committed.

package watchlist

import (
	"context"
	"encoding/json/v2"
	"errors"
	"fmt"
	"log/slog"
	"time"
)

// errEventStoreNotConfigured is the one failure every path that needs the
// configured store reports before the daemon has activated one.
var errEventStoreNotConfigured = errors.New("watchlist event store is not configured")

func appendWatchlistEvent(eventType EventType, itemID string, payload eventPayloadData) error {
	if payload == nil {
		payload = eventPayloadData{}
	}
	return appendWatchlistEventRecord(Event{
		Timestamp: time.Now().UTC(),
		Type:      eventType,
		ItemID:    cleanID(itemID),
		Payload:   payload,
	})
}

func appendWatchlistEventRecord(event Event) error {
	store := currentEventStore()
	if store == nil {
		return errEventStoreNotConfigured
	}
	return appendEventRecord(store, event)
}

type eventAppender interface {
	Append(context.Context, Event) (Event, error)
}

func appendEventRecord(store eventAppender, event Event) error {
	if event.Timestamp.IsZero() {
		event.Timestamp = time.Now().UTC()
	}
	if event.ItemID != "" {
		event.ItemID = cleanID(event.ItemID)
	}
	if event.Payload == nil {
		event.Payload = eventPayloadData{}
	}
	appended, err := store.Append(context.Background(), event)
	if err != nil {
		return &eventAppendError{mayHaveCommitted: appended.ID != "", err: err}
	}
	return nil
}

type eventAppendError struct {
	mayHaveCommitted bool
	err              error
}

func (err *eventAppendError) Error() string { return err.err.Error() }

func (err *eventAppendError) Unwrap() error { return err.err }

func eventAppendMayHaveCommitted(err error) bool {
	var appendErr *eventAppendError
	return errors.As(err, &appendErr) && appendErr.mayHaveCommitted
}

func RefreshEventStoreFromDisk() {
	if currentEventStore() == nil {
		if err := configureEventStoreFromSnapshot(context.Background(), nil); err != nil {
			slog.Error("Failed to activate watchlist event store after Git sync", "error", err)
			return
		}
	}
	store, ok := currentEventStore().(*JSONLStore)
	if !ok {
		return
	}
	_, err := withStorageLockErr(func() (struct{}, error) {
		store.InvalidateCache()
		if err := recoverPendingPatchLocked(); err != nil {
			return struct{}{}, fmt.Errorf("recover patch after Git sync: %w", err)
		}
		return struct{}{}, nil
	})
	if err != nil {
		slog.Error("Failed to refresh watchlist event state after Git sync", "error", err)
		return
	}
	GlobalHub.Broadcast()
}

func compactConfiguredStore(ctx context.Context, isMaster bool) error {
	store := currentEventStore()
	if store == nil {
		return nil
	}
	_, err := store.Compact(ctx, isMaster, DefaultCompactionSize)
	return err
}

// generateConfiguredSnapshot forces compaction; Compact serializes it with
// journal appends and periodic compaction.
func generateConfiguredSnapshot(ctx context.Context) (bool, error) {
	store := currentEventStore()
	if store == nil {
		return false, errEventStoreNotConfigured
	}
	return store.Compact(ctx, true, 1)
}

func eventPayload(key eventPayloadKey, value any) (eventPayloadData, error) {
	encoded, err := json.Marshal(value)
	if err != nil {
		return nil, fmt.Errorf("encode event payload %q: %w", key, err)
	}
	return eventPayloadData{key: encoded}, nil
}
