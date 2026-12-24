// Appends watchlist events and reports whether a failed append may have committed.

package storage

import (
	"context"
	"encoding/json/v2"
	"errors"
	"fmt"
	"log/slog"
	"time"

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
)

// errEventStoreNotConfigured is the one failure every path that needs the
// configured store reports before the daemon has activated one.
var ErrEventStoreNotConfigured = errors.New("watchlist event store is not configured")

func appendWatchlistEvent(eventType core.EventType, itemID string, payload core.EventPayloadData) error {
	if payload == nil {
		payload = core.EventPayloadData{}
	}
	return appendWatchlistEventRecord(core.Event{
		Timestamp: time.Now().UTC(),
		Type:      eventType,
		ItemID:    core.CleanID(itemID),
		Payload:   payload,
	})
}

func appendWatchlistEventRecord(event core.Event) error {
	store := core.CurrentEventStore()
	if store == nil {
		return ErrEventStoreNotConfigured
	}
	return appendEventRecord(store, event)
}

type eventAppender interface {
	Append(context.Context, core.Event) (core.Event, error)
}

func appendEventRecord(store eventAppender, event core.Event) error {
	if event.Timestamp.IsZero() {
		event.Timestamp = time.Now().UTC()
	}
	if event.ItemID != "" {
		event.ItemID = core.CleanID(event.ItemID)
	}
	if event.Payload == nil {
		event.Payload = core.EventPayloadData{}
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
	if core.CurrentEventStore() == nil {
		if err := ConfigureEventStoreFromSnapshot(context.Background(), nil); err != nil {
			slog.Error("Failed to activate watchlist event store after Git sync", "error", err)
			return
		}
	}
	store, ok := core.CurrentEventStore().(*JSONLStore)
	if !ok {
		return
	}
	_, err := core.WithStorageLockErr(func() (struct{}, error) {
		store.InvalidateCache()
		if err := RecoverPendingPatchLocked(); err != nil {
			return struct{}{}, fmt.Errorf("recover patch after Git sync: %w", err)
		}
		return struct{}{}, nil
	})
	if err != nil {
		slog.Error("Failed to refresh watchlist event state after Git sync", "error", err)
		return
	}
	core.GlobalHub.Broadcast()
}

func CompactConfiguredStore(ctx context.Context, isMaster bool) error {
	store := core.CurrentEventStore()
	if store == nil {
		return nil
	}
	_, err := store.Compact(ctx, isMaster, DefaultCompactionSize)
	return err
}

// generateConfiguredSnapshot forces compaction; Compact serializes it with
// journal appends and periodic compaction.
func GenerateConfiguredSnapshot(ctx context.Context) (bool, error) {
	store := core.CurrentEventStore()
	if store == nil {
		return false, ErrEventStoreNotConfigured
	}
	return store.Compact(ctx, true, 1)
}

func eventPayload(key core.EventPayloadKey, value any) (core.EventPayloadData, error) {
	encoded, err := json.Marshal(value)
	if err != nil {
		return nil, fmt.Errorf("encode event payload %q: %w", key, err)
	}
	return core.EventPayloadData{key: encoded}, nil
}
