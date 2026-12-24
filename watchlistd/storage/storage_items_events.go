// Builds the event an item write journals, including its JSON delta.

package storage

import (
	"bytes"
	"encoding/json/jsontext"
	"encoding/json/v2"
	"fmt"
	"time"

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	"github.com/samber/lo"
)

func saveItemLocked(item core.MediaItem) error {
	return saveItemLockedWithEffects(item, "", "", nil)
}

func saveItemLockedWithEffects(item core.MediaItem, operationID, fingerprint string, tagSuppressions *[]string) error {
	return saveItemLockedWithManualMetadataClears(item, operationID, fingerprint, tagSuppressions, nil)
}

func saveItemLockedWithManualMetadataClears(item core.MediaItem, operationID, fingerprint string,
	tagSuppressions *[]string, clearManual []core.MediaItemJSONField,
) error {
	current, err := getItemLockedWithError(core.CleanID(item.ID))
	if err != nil {
		return err
	}
	event, err := BuildItemEventWithEffects(current, item, operationID, fingerprint, tagSuppressions)
	if err != nil {
		return err
	}
	if event.Type == "" {
		return nil
	}
	if len(clearManual) > 0 {
		clears := make([]string, 0, len(clearManual))
		for _, field := range clearManual {
			clears = append(clears, string(field))
		}
		encoded, err := json.Marshal(clears)
		if err != nil {
			return fmt.Errorf("encode manual metadata clear fields: %w", err)
		}
		if event.Payload == nil {
			event.Payload = make(core.EventPayloadData)
		}
		event.Payload[core.ManualMetadataClearKey] = encoded
	}
	return appendWatchlistEventRecord(event)
}

func BuildItemEventWithEffects(current *core.MediaItem, item core.MediaItem, operationID, fingerprint string, tagSuppressions *[]string) (core.Event, error) {
	item.ID = core.CleanID(item.ID)
	if item.AddedAt.IsZero() {
		item.AddedAt = time.Now().UTC()
	}
	if item.Type == "" {
		item.Type = core.MediaTypeTV
	}
	if item.Tags == nil {
		item.Tags = lo.ToPtr([]string{})
	}
	core.NormalizeMediaItem(&item)
	payload, err := ItemUpsertEventPayload(current, item)
	if err != nil {
		return core.Event{}, err
	}
	eventType := core.EventItemUpsert
	if len(payload) == 0 {
		switch {
		case operationID != "":
			eventType = core.EventPatchReceipt
		case tagSuppressions != nil:
			eventType = core.EventTagSuppressionsSet
		default:
			return core.Event{}, nil
		}
		payload = core.EventPayloadData{}
	}
	if tagSuppressions != nil {
		encoded, err := json.Marshal(*tagSuppressions)
		if err != nil {
			return core.Event{}, fmt.Errorf("encode tag suppression event: %w", err)
		}
		payload[core.EventTagSuppressionsKey] = encoded
	}
	return core.Event{
		Timestamp:   time.Now().UTC(),
		Type:        eventType,
		ItemID:      item.ID,
		Payload:     payload,
		OperationID: operationID,
		Fingerprint: fingerprint,
	}, nil
}

// DATA CONTRACT: partial=false is authoritative, clearing every nullable field it
// omits, so a delta sent as a full payload wipes fields on replay.
func ItemUpsertEventPayload(current *core.MediaItem, item core.MediaItem) (core.EventPayloadData, error) {
	if current == nil {
		encoded, err := json.Marshal(item)
		if err != nil {
			return nil, fmt.Errorf("encode item event: %w", err)
		}
		return core.ItemUpsertPayload(encoded, false), nil
	}
	delta, err := ComputeJSONDelta(current, item)
	if err != nil {
		return nil, err
	}
	if len(delta) == 0 {
		return nil, nil
	}
	encodedDelta, err := json.Marshal(delta)
	if err != nil {
		return nil, fmt.Errorf("encode item event delta: %w", err)
	}
	return core.ItemUpsertPayload(encodedDelta, true), nil
}

func ComputeJSONDelta(original, updated any) (map[string]jsontext.Value, error) {
	if item, ok := original.(core.MediaItem); ok {
		core.NormalizeMediaItem(&item)
		original = item
	}
	if item, ok := updated.(core.MediaItem); ok {
		core.NormalizeMediaItem(&item)
		updated = item
	}
	origBytes, err := json.Marshal(original)
	if err != nil {
		return nil, err
	}
	updBytes, err := json.Marshal(updated)
	if err != nil {
		return nil, err
	}
	var origMap, updMap map[string]jsontext.Value
	if err := json.Unmarshal(origBytes, &origMap); err != nil {
		return nil, err
	}
	if err := json.Unmarshal(updBytes, &updMap); err != nil {
		return nil, err
	}

	delta := make(map[string]jsontext.Value)
	for k, v := range updMap {
		if k != core.MediaItemIDFieldName && !bytes.Equal(origMap[k], v) {
			delta[k] = v
		}
	}
	for k := range origMap {
		if k != core.MediaItemIDFieldName {
			if _, exists := updMap[k]; !exists {
				delta[k] = core.JsonNullValue
			}
		}
	}
	return delta, nil
}

// providerFieldChanged reports whether a provider call produced a different
// value for a field than the copy it started from.
