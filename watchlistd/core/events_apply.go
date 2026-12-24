// Replay: applies one event to the in-memory watchlist state.

package core

import (
	"encoding/json/jsontext"
	"encoding/json/v2"
	"errors"
	"fmt"
	"slices"

	"github.com/samber/lo"
)

// Journals are append-only history from every past build: a full upsert clears
// omitted/null fields, and requiring a new field refuses older lines. Compact
// before tightening a check.
func ApplyEvent(state *WatchlistState, event Event) error {
	id := CleanID(event.ItemID)
	previous, previouslyFound, _ := itemFromState(state, id)
	replayed, err := operationAlreadyApplied(state, event)
	if err != nil || replayed {
		return err
	}

	manual, err := manualMetadataFromEvent(event)
	if err != nil {
		return err
	}
	if err := manual.Apply(&MediaItem{}); err != nil {
		return err
	}

	if applied, err := applyEventBody(state, event, id); err != nil || !applied {
		return err
	}
	if previouslyFound {
		updated, found, _ := itemFromState(state, id)
		if found && previous.Type != updated.Type && updated.Type == MediaTypeMovie {
			// These fields came from the old medium's provider. A stale manual
			// override must not restore them after the type change clears them.
			delete(state.ManualMetadata, id)
		}
	}
	if err := clearManualMetadataForUpsert(state, event, id, manual); err != nil {
		return err
	}
	if err := clearManualMetadataFromEvent(state, event, id); err != nil {
		return err
	}
	if err := applyEventTagSuppressions(state, event, id); err != nil {
		return err
	}
	recordOperationReceipt(state, event)
	state.recordManualMetadata(id, manual)
	return storeManualMetadata(state, id)
}

// A newer journal upsert takes ownership of each metadata field it explicitly
// writes. Manual metadata protects a PATCH from an older provider overlay; it
// must not roll back a later provider or watch order update during replay.
func clearManualMetadataForUpsert(state *WatchlistState, event Event, id string, current manualMetadata) error {
	if event.Type != EventItemUpsert {
		return nil
	}
	var delta map[string]jsontext.Value
	if err := json.Unmarshal(event.Payload[ItemUpsertItemKey], &delta); err != nil {
		return fmt.Errorf("decode item upsert fields for manual metadata: %w", err)
	}
	fields := state.ManualMetadata[id]
	for _, field := range []MediaItemJSONField{MediaStatusField, MediaSynopsisField, MediaTotalUnitsField} {
		if _, touched := delta[string(field)]; touched {
			if _, manuallyOwned := current[field]; !manuallyOwned {
				delete(fields, field)
			}
		}
	}
	if len(fields) == 0 {
		delete(state.ManualMetadata, id)
	}
	return nil
}

func clearManualMetadataFromEvent(state *WatchlistState, event Event, id string) error {
	raw, present := event.Payload[ManualMetadataClearKey]
	if !present {
		return nil
	}
	var names []MediaItemJSONField
	if err := json.Unmarshal(raw, &names); err != nil {
		return fmt.Errorf("decode manual metadata clear fields: %w", err)
	}
	fields := state.ManualMetadata[id]
	for _, name := range names {
		switch name {
		case MediaStatusField, MediaSynopsisField, MediaTotalUnitsField:
			delete(fields, name)
		default:
			return fmt.Errorf("unknown manual metadata clear field %q", name)
		}
	}
	if len(fields) == 0 {
		delete(state.ManualMetadata, id)
	}
	return nil
}

// A receipt is how a retried mutation stops being applied twice: the same
// operation id with the same fingerprint is a replay, a different one is a bug
// in whatever generated it.
func operationAlreadyApplied(state *WatchlistState, event Event) (bool, error) {
	if event.OperationID == "" {
		return false, nil
	}
	if event.Fingerprint == "" {
		return false, errors.New("operation fingerprint is required")
	}
	if state.OperationReceipts == nil {
		state.OperationReceipts = make(map[string]string)
	}
	prior, found := state.OperationReceipts[event.OperationID]
	if found && prior != event.Fingerprint {
		return false, fmt.Errorf("%w: %q", ErrOperationIDReused, event.OperationID)
	}
	return found, nil
}

func recordOperationReceipt(state *WatchlistState, event Event) {
	if event.OperationID == "" {
		return
	}
	state.OperationReceipts[event.OperationID] = event.Fingerprint
}

// applyEventBody applies the event's own payload. `false` means the event was
// recognised but had nothing to do -- a retired type in an old journal, or a row
// that no longer exists -- and the caller stops without recording a receipt.
func applyEventBody(state *WatchlistState, event Event, id string) (bool, error) {
	switch event.Type {
	case EventItemUpsert:
		return applyItemUpsertEvent(state, event, id)
	case EventItemProgressSet:
		return applyProgressEvent(state, event, id)
	case EventItemPlaybackSet:
		// Legacy no-op keeps old journals replayable instead of blocking compaction.
		return false, nil
	case EventItemBacklogSet:
		return applyBacklogEvent(state, event, id)
	case EventItemDeleted:
		return applyDeleteEvent(state, event, id)
	case EventItemRestored:
		return applyRestoreEvent(state, event, id)
	case EventItemPurged:
		delete(state.Items, id)
		delete(state.Trash, id)
		delete(state.ManualMetadata, id)
		state.Ignored[id] = struct{}{}
		return true, nil
	case EventIgnoredAdd:
		state.Ignored[id] = struct{}{}
		return true, nil
	case EventIgnoredRemove:
		delete(state.Ignored, id)
		return true, nil
	case EventCustomOrderSet:
		return true, applyCustomOrderEvent(state, event)
	case EventPatchReceipt:
		// The event exists to replicate a successful patch with no shared item delta.
		return true, nil
	case EventTagSuppressionsSet:
		// The shared event carries a TVMaze tag suppression change.
		return true, nil
	default:
		return false, fmt.Errorf("unsupported event type %q", event.Type)
	}
}

func applyBacklogEvent(state *WatchlistState, event Event, id string) (bool, error) {
	item, ok, trashed := itemFromState(state, id)
	if !ok {
		if missingItemIsTerminal(state, id) {
			return false, nil
		}
		return false, fmt.Errorf("backlog event for unknown item %s", id)
	}
	var backlog bool
	if err := json.Unmarshal(event.Payload[EventBacklogKey], &backlog); err != nil {
		return false, fmt.Errorf("decode backlog payload: %w", err)
	}
	// A cleared flag is absent, not false: the item shape treats nil as "no".
	if backlog {
		item.IsBacklog = &backlog
	} else {
		item.IsBacklog = nil
	}
	stampUpdatedAt(&item, event.Timestamp)
	storeItem(state, id, item, trashed)
	return true, nil
}

func applyDeleteEvent(state *WatchlistState, event Event, id string) (bool, error) {
	item, ok := state.Items[id]
	if !ok {
		_, alreadyTrashed := state.Trash[id]
		return false, missingItemMutation(state, id, alreadyTrashed, "delete")
	}
	deleted := true
	item.IsDeleted = &deleted
	stampUpdatedAt(&item, event.Timestamp)
	delete(state.Items, id)
	state.Trash[id] = item
	return true, nil
}

// missingItemMutation answers a mutation whose item is absent from its source
// map. The other map holding it means a peer replay already moved it, and a
// terminal delete justifies the no-op; anything else is an unknown item.
func missingItemMutation(state *WatchlistState, id string, presentInOther bool, verb string) error {
	if presentInOther || missingItemIsTerminal(state, id) {
		return nil
	}
	return fmt.Errorf("%s event for unknown item %s", verb, id)
}

func applyRestoreEvent(state *WatchlistState, event Event, id string) (bool, error) {
	item, ok := state.Trash[id]
	if !ok {
		_, alreadyRestored := state.Items[id]
		return false, missingItemMutation(state, id, alreadyRestored, "restore")
	}
	stampUpdatedAt(&item, event.Timestamp)
	delete(state.Trash, id)
	item.IsDeleted = nil
	state.Items[id] = item
	return true, nil
}

func applyCustomOrderEvent(state *WatchlistState, event Event) error {
	var order []string
	if err := json.Unmarshal(event.Payload[EventOrderKey], &order); err != nil {
		return fmt.Errorf("decode custom order: %w", err)
	}
	state.CustomOrder = order
	return nil
}

// Tag suppressions travel on any event type, so they are applied after the body.
func applyEventTagSuppressions(state *WatchlistState, event Event, id string) error {
	raw, found := event.Payload[EventTagSuppressionsKey]
	if !found {
		return nil
	}
	var tags []string
	if err := json.Unmarshal(raw, &tags); err != nil {
		return fmt.Errorf("decode tag suppressions: %w", err)
	}
	if state.TagSuppressions == nil {
		state.TagSuppressions = make(map[string][]string)
	}
	state.TagSuppressions[id] = slices.Clone(tags)
	return nil
}

// Manual metadata lives beside the item, so a later provider refresh cannot
// overwrite what the user typed.
func storeManualMetadata(state *WatchlistState, id string) error {
	item, found, trashed := itemFromState(state, id)
	if !found {
		return nil
	}
	if err := state.ManualMetadata[id].Apply(&item); err != nil {
		return err
	}
	storeItem(state, id, item, trashed)
	return nil
}

// withoutPlaybackFields drops what history/<host>.json owns: a replayed journal
// line or an upsert must never persist a resume position.
func WithoutPlaybackFields(item MediaItem) MediaItem {
	item.LastWatchedAt = nil
	item.LastWatchedPath = nil
	item.LastWatchedPosition = nil
	item.TorrentLastWatchedAt = nil
	item.TorrentLastWatchedPath = nil
	item.TorrentLastWatchedPosition = nil
	item.TorrentLastWatchedSource = nil
	item.TorrentLastWatchedHash = nil
	item.TorrentLastWatchedFileID = nil
	item.ViewHistory = nil
	return item
}

func withPlaybackFieldsFrom(item, source MediaItem) MediaItem {
	item.LastWatchedAt = source.LastWatchedAt
	item.LastWatchedPath = source.LastWatchedPath
	item.LastWatchedPosition = source.LastWatchedPosition
	item.TorrentLastWatchedAt = source.TorrentLastWatchedAt
	item.TorrentLastWatchedPath = source.TorrentLastWatchedPath
	item.TorrentLastWatchedPosition = source.TorrentLastWatchedPosition
	item.TorrentLastWatchedSource = source.TorrentLastWatchedSource
	item.TorrentLastWatchedHash = source.TorrentLastWatchedHash
	item.TorrentLastWatchedFileID = source.TorrentLastWatchedFileID
	item.ViewHistory = CloneViewHistory(source.ViewHistory)
	return item
}

// applyItemUpsertEvent reports whether the line applied. A partial upsert for an
// id another host purged is a no-op that must not record a receipt or replay
// metadata either, so the caller stops where the old switch returned nil.
func applyItemUpsertEvent(state *WatchlistState, event Event, id string) (bool, error) {
	itemPayload := event.Payload[ItemUpsertItemKey]
	rawPartial, found := event.Payload[ItemUpsertPartialKey]
	if !found {
		return false, errors.New("partial flag is required")
	}
	var partial bool
	if err := json.Unmarshal(rawPartial, &partial); err != nil {
		return false, fmt.Errorf("decode partial flag: %w", err)
	}
	if len(itemPayload) == 0 {
		return false, errors.New("item payload is required")
	}
	existing, found, trashed := itemFromState(state, id)
	var item MediaItem
	if found && partial {
		merged, err := MergeItemPayload(existing, itemPayload, id)
		if err != nil {
			return false, fmt.Errorf("decode item payload: %w", err)
		}
		item = merged
	} else {
		if !found && partial {
			if missingItemIsTerminal(state, id) {
				return false, nil
			}
			return false, fmt.Errorf("partial item upsert for unknown item %s", id)
		}
		// Non-partial is authoritative: omitted nullable fields mean "clear".
		if err := json.Unmarshal(itemPayload, &item); err != nil {
			return false, fmt.Errorf("decode item payload: %w", err)
		}
	}
	item.ID = id
	if trashed {
		deleted := true
		item.IsDeleted = &deleted
	} else {
		item.IsDeleted = nil
	}
	item = WithoutPlaybackFields(item)
	if found {
		item = withPlaybackFieldsFrom(item, existing)
	}
	NormalizeMediaItem(&item)
	// The change time is derived, never supplied by a client payload.
	item.UpdatedAt = nil
	stampUpdatedAt(&item, event.Timestamp)
	storeItem(state, id, item, trashed)
	return true, nil
}

// applyProgressEvent reports whether the line applied: a progress write for a
// purged id is ignored, and must not record a receipt either.
func applyProgressEvent(state *WatchlistState, event Event, id string) (bool, error) {
	item, ok, trashed := itemFromState(state, id)
	if !ok {
		if missingItemIsTerminal(state, id) {
			return false, nil
		}
		return false, fmt.Errorf("progress event for unknown item %s", id)
	}
	payload, progressCleared, err := decodeProgressEvent(event)
	if err != nil {
		return false, err
	}
	progressCleared, err = applySeasonMark(&item, event, &payload, progressCleared)
	if err != nil {
		return false, err
	}
	if progressCleared {
		item.Progress = nil
	} else if payload.Progress != nil {
		item.Progress = ClonePointer(payload.Progress)
	}
	markedAt := event.Timestamp.UTC()
	item.ProgressUpdatedAt = &markedAt
	applyCompletion(&item, event, payload, progressCleared)
	stampUpdatedAt(&item, event.Timestamp)
	storeItem(state, id, item, trashed)
	return true, nil
}

// Keys are decoded separately so an explicit null stays distinguishable from an
// absent one: null clears the field, absent leaves it alone.
func decodeProgressEvent(event Event) (payload progressEventPayload, cleared bool, err error) {
	if raw := event.Payload[EventProgressKey]; len(raw) > 0 {
		if PayloadClearsField(raw) {
			cleared = true
		} else if err := json.Unmarshal(raw, &payload.Progress); err != nil {
			return payload, false, fmt.Errorf("decode progress payload: %w", err)
		}
	}
	if raw := event.Payload[EventCompletedKey]; len(raw) > 0 {
		if err := json.Unmarshal(raw, &payload.Completed); err != nil {
			return payload, false, fmt.Errorf("decode completion flag: %w", err)
		}
	}
	if raw := event.Payload[EventCompletedAtKey]; len(raw) > 0 {
		if err := json.Unmarshal(raw, &payload.CompletedAt); err != nil {
			return payload, false, fmt.Errorf("decode completion timestamp: %w", err)
		}
	}
	return payload, cleared, nil
}

// A season mark says how much of a season is watched; it rewrites progress and
// completion for that season, and clears the premiere pins a change invalidates.
// Older events instead carry the exact premiere fields the caller cleared.
func applySeasonMark(item *MediaItem, event Event, payload *progressEventPayload, cleared bool) (bool, error) {
	raw := event.Payload[EventSeasonMarkKey]
	if len(raw) == 0 {
		if PayloadClearsField(event.Payload[EventPremiereSeasonKey]) {
			item.PremiereStartedSeason = nil
		}
		if PayloadClearsField(event.Payload[EventPremiereDateKey]) {
			item.PremiereStartedDate = nil
		}
		return cleared, nil
	}
	var mark SeasonMark
	if err := json.Unmarshal(raw, &mark); err != nil {
		return cleared, fmt.Errorf("decode season mark: %w", err)
	}
	current := lo.FromPtr(item.Progress)
	progress := mark.ProgressAfter(current)
	payload.Progress = lo.EmptyableToPtr(progress)
	payload.Completed = lo.ToPtr(mark.Total > 0 && progress >= mark.Total)
	if progress != current {
		item.PremiereStartedSeason = nil
		item.PremiereStartedDate = nil
	}
	return progress == 0, nil
}

// Explicit progress is authoritative: marking one season watched completes that
// season, not the show. Derive the total only when completion was sent without a
// position (matches SetProgress).
func applyCompletion(item *MediaItem, event Event, payload progressEventPayload, cleared bool) {
	if payload.Completed == nil {
		return
	}
	if !*payload.Completed {
		item.CompletedAt = nil
		return
	}
	completedAt := event.Timestamp.UTC()
	if payload.CompletedAt != nil && !payload.CompletedAt.IsZero() {
		completedAt = *payload.CompletedAt
	}
	item.CompletedAt = &completedAt
	if payload.Progress == nil && !cleared && item.Progress == nil && item.HasUnitCount() {
		item.Progress = ClonePointer(item.TotalUnits)
	}
}

type SeasonMark struct {
	Unit    uint32 `json:"unit"`
	Watched bool   `json:"watched"`
	Total   uint32 `json:"total"`
}

func (mark SeasonMark) ProgressAfter(current uint32) uint32 {
	if mark.Watched {
		return max(current, mark.Unit)
	}
	if mark.Unit > 0 {
		return min(current, mark.Unit-1)
	}
	return current
}
