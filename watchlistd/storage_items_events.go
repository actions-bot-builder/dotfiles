// Builds the event an item write journals, including its JSON delta.

package watchlist

import (
	"bytes"
	"encoding/json/jsontext"
	"encoding/json/v2"
	"fmt"
	"time"

	"github.com/samber/lo"
)

func saveItemLocked(item MediaItem) error {
	return saveItemLockedWithEffects(item, "", "", nil)
}

func saveItemLockedWithEffects(item MediaItem, operationID, fingerprint string, tagSuppressions *[]string) error {
	return saveItemLockedWithManualMetadataClears(item, operationID, fingerprint, tagSuppressions, nil)
}

func saveItemLockedWithManualMetadataClears(item MediaItem, operationID, fingerprint string,
	tagSuppressions *[]string, clearManual []mediaItemJSONField,
) error {
	current, err := getItemLockedWithError(cleanID(item.ID))
	if err != nil {
		return err
	}
	event, err := buildItemEventWithEffects(current, item, operationID, fingerprint, tagSuppressions)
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
			event.Payload = make(eventPayloadData)
		}
		event.Payload[manualMetadataClearKey] = encoded
	}
	return appendWatchlistEventRecord(event)
}

func buildItemEventWithEffects(current *MediaItem, item MediaItem, operationID, fingerprint string, tagSuppressions *[]string) (Event, error) {
	item.ID = cleanID(item.ID)
	if item.AddedAt.IsZero() {
		item.AddedAt = time.Now().UTC()
	}
	if item.Type == "" {
		item.Type = MediaTypeTV
	}
	if item.Tags == nil {
		item.Tags = lo.ToPtr([]string{})
	}
	normalizeMediaItem(&item)
	payload, err := itemUpsertEventPayload(current, item)
	if err != nil {
		return Event{}, err
	}
	eventType := EventItemUpsert
	if len(payload) == 0 {
		switch {
		case operationID != "":
			eventType = EventPatchReceipt
		case tagSuppressions != nil:
			eventType = EventTagSuppressionsSet
		default:
			return Event{}, nil
		}
		payload = eventPayloadData{}
	}
	if tagSuppressions != nil {
		encoded, err := json.Marshal(*tagSuppressions)
		if err != nil {
			return Event{}, fmt.Errorf("encode tag suppression event: %w", err)
		}
		payload[eventTagSuppressionsKey] = encoded
	}
	return Event{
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
func itemUpsertEventPayload(current *MediaItem, item MediaItem) (eventPayloadData, error) {
	if current == nil {
		encoded, err := json.Marshal(item)
		if err != nil {
			return nil, fmt.Errorf("encode item event: %w", err)
		}
		return itemUpsertPayload(encoded, false), nil
	}
	delta, err := computeJSONDelta(current, item)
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
	return itemUpsertPayload(encodedDelta, true), nil
}

func computeJSONDelta(original, updated any) (map[string]jsontext.Value, error) {
	if item, ok := original.(MediaItem); ok {
		normalizeMediaItem(&item)
		original = item
	}
	if item, ok := updated.(MediaItem); ok {
		normalizeMediaItem(&item)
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
		if k != mediaItemIDFieldName && !bytes.Equal(origMap[k], v) {
			delta[k] = v
		}
	}
	for k := range origMap {
		if k != mediaItemIDFieldName {
			if _, exists := updMap[k]; !exists {
				delta[k] = jsonNullValue
			}
		}
	}
	return delta, nil
}

// providerFieldChanged reports whether a provider call produced a different
// value for a field than the copy it started from.
