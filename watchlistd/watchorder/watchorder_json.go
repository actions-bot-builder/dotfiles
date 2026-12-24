// Canonical JSON encoding for watch_orders.json.

package watchorder

import (
	"encoding/json/jsontext"
	"encoding/json/v2"
	"fmt"
	"strings"

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
)

var (
	watchOrdersJSONStructFields      = core.JsonStructFieldsFor(WatchOrdersContainer{})
	watchOrderRecordJSONStructFields = core.JsonStructFieldsFor(WatchOrderRecord{})
	watchOrderEntryJSONStructFields  = core.JsonStructFieldsFor(WatchOrderStoredEntry{})
	watchOrdersJSONFields            = watchOrdersJSONStructFields.Names()
	watchOrderRecordJSONFields       = watchOrderRecordJSONStructFields.Names()
	watchOrderEntryJSONFields        = watchOrderEntryJSONStructFields.Names()
	watchOrdersFieldName             = watchOrdersJSONStructFields.Key("Orders")
)

func normalizedWatchOrderRecords(orders map[string]WatchOrderRecord) (map[string]WatchOrderRecord, error) {
	normalized := make(map[string]WatchOrderRecord, len(orders))
	for key, record := range orders {
		if record.Items != nil {
			items := make([]WatchOrderStoredEntry, len(record.Items))
			copy(items, record.Items)
			record.Items = items
		}
		if record.Overrides != nil {
			overrides := make(map[string]map[WatchOrderOverrideField]string, len(record.Overrides))
			for entryID, fields := range record.Overrides {
				var clonedFields map[WatchOrderOverrideField]string
				if fields != nil {
					clonedFields = make(map[WatchOrderOverrideField]string, len(fields))
					for field, value := range fields {
						clonedFields[field] = value
					}
				}
				overrides[entryID] = clonedFields
			}
			record.Overrides = overrides
		}
		if record.LastCheckedAt != nil {
			checkedAt := *record.LastCheckedAt
			record.LastCheckedAt = &checkedAt
		}
		normalized[key] = record
	}
	return PruneDuplicateWatchOrders(normalized)
}

// marshalWatchOrders keeps the canonical encoding for fields this build owns,
// while carrying opaque fields from the prior document by record key and entry ID.
func marshalWatchOrders(existing []byte, hasExisting bool, orders map[string]WatchOrderRecord) ([]byte, error) {
	normalized, err := normalizedWatchOrderRecords(orders)
	if err != nil {
		return nil, err
	}
	canonical, err := core.MarshalIndentFour(CanonicalWatchOrders(normalized), json.Deterministic(true))
	if err != nil {
		return nil, fmt.Errorf("encode watch orders: %w", err)
	}
	if !hasExisting {
		return canonical, nil
	}

	var previousContainer WatchOrdersContainer
	if err := json.Unmarshal(existing, &previousContainer); err != nil {
		return nil, fmt.Errorf("decode existing watch orders before save: %w", err)
	}
	if previousContainer.Orders == nil {
		return nil, fmt.Errorf("decode existing watch orders before save: missing orders object")
	}

	previousRoot, err := decodeJSONObject(existing, "existing watch orders")
	if err != nil {
		return nil, err
	}
	nextRoot, err := decodeJSONObject(canonical, "encoded watch orders")
	if err != nil {
		return nil, err
	}
	previousOrders, err := decodeObjectField(previousRoot, watchOrdersFieldName, "existing watch orders")
	if err != nil {
		return nil, err
	}
	nextOrders, err := decodeObjectField(nextRoot, watchOrdersFieldName, "encoded watch orders")
	if err != nil {
		return nil, err
	}

	mergeUnknownJSONFields(previousRoot, nextRoot, watchOrdersJSONFields)
	for key, nextRawRecord := range nextOrders {
		previousKey, previousRawRecord, found, err := matchingPreviousWatchOrderRecord(
			key, nextRawRecord, previousOrders,
		)
		if err != nil {
			return nil, err
		}
		if !found {
			continue
		}

		previousRecord, err := decodeJSONObject(previousRawRecord, "existing watch order record "+previousKey)
		if err != nil {
			return nil, err
		}
		nextRecord, err := decodeJSONObject(nextRawRecord, "encoded watch order record "+key)
		if err != nil {
			return nil, err
		}
		mergeUnknownJSONFields(previousRecord, nextRecord, watchOrderRecordJSONFields)
		if err := mergeWatchOrderEntryFields(previousRecord, nextRecord, key); err != nil {
			return nil, err
		}
		nextOrders[key], err = marshalRawJSONObject(nextRecord, "watch order record "+key)
		if err != nil {
			return nil, err
		}
	}

	nextRoot[watchOrdersFieldName], err = marshalRawJSONObject(nextOrders, "watch orders")
	if err != nil {
		return nil, err
	}
	return core.MarshalIndentFour(nextRoot, json.Deterministic(true))
}

func matchingPreviousWatchOrderRecord(key string, nextRaw jsontext.Value,
	previousOrders map[string]jsontext.Value) (string, jsontext.Value, bool, error) {
	if previousRaw, ok := previousOrders[key]; ok {
		previousRecord, err := decodeJSONObject(previousRaw, "existing watch order record "+key)
		if err != nil {
			return "", nil, false, err
		}
		nextRecord, err := decodeJSONObject(nextRaw, "encoded watch order record "+key)
		if err != nil {
			return "", nil, false, err
		}
		previousID, err := watchOrderJSONWatchlistID(previousRecord)
		if err != nil {
			return "", nil, false, err
		}
		nextID, err := watchOrderJSONWatchlistID(nextRecord)
		if err != nil {
			return "", nil, false, err
		}
		if previousID != "" && nextID != "" && !strings.EqualFold(previousID, nextID) {
			return "", nil, false, fmt.Errorf("watch order key %q changed identity; refusing to move opaque fields", key)
		}
		return key, previousRaw, true, nil
	}

	nextRecord, err := decodeJSONObject(nextRaw, "encoded watch order record "+key)
	if err != nil {
		return "", nil, false, err
	}
	nextID, err := watchOrderJSONWatchlistID(nextRecord)
	if err != nil {
		return "", nil, false, err
	}
	if nextID == "" {
		return "", nil, false, nil
	}

	matchedKey := ""
	var matched jsontext.Value
	for previousKey, previousRaw := range previousOrders {
		previousRecord, err := decodeJSONObject(previousRaw, "existing watch order record "+previousKey)
		if err != nil {
			return "", nil, false, err
		}
		previousID, err := watchOrderJSONWatchlistID(previousRecord)
		if err != nil {
			return "", nil, false, err
		}
		if previousID == "" || !strings.EqualFold(previousID, nextID) {
			continue
		}
		if matchedKey != "" {
			return "", nil, false, fmt.Errorf("watchlist id %q is duplicated in persisted watch orders", nextID)
		}
		matchedKey = previousKey
		matched = previousRaw
	}
	return matchedKey, matched, matchedKey != "", nil
}

func watchOrderJSONWatchlistID(record map[string]jsontext.Value) (string, error) {
	raw, ok := record[watchOrderRecordJSONStructFields.Key("WatchlistID")]
	if !ok || string(raw) == "null" {
		return "", nil
	}
	var id string
	if err := json.Unmarshal(raw, &id); err != nil {
		return "", fmt.Errorf("decode watch order identity: %w", err)
	}
	return strings.TrimSpace(id), nil
}

func mergeWatchOrderEntryFields(previousRecord, nextRecord map[string]jsontext.Value, key string) error {
	itemsFieldName := watchOrderRecordJSONStructFields.Key("Items")
	previousItems, err := rawJSONArray(previousRecord[itemsFieldName], "existing items for watch order "+key)
	if err != nil {
		return err
	}
	nextItems, err := rawJSONArray(nextRecord[itemsFieldName], "encoded items for watch order "+key)
	if err != nil {
		return err
	}
	previousByID := make(map[uint64]jsontext.Value, len(previousItems))
	for _, item := range previousItems {
		id, err := watchOrderJSONEntryID(item, "existing watch order "+key)
		if err != nil {
			return err
		}
		if _, duplicate := previousByID[id]; duplicate {
			return fmt.Errorf("watch order %q has duplicate entry id %d; refusing ambiguous field preservation", key, id)
		}
		previousByID[id] = item
	}

	mergedItems := make([]jsontext.Value, 0, len(nextItems))
	seen := make(map[uint64]struct{}, len(nextItems))
	for _, nextRaw := range nextItems {
		id, err := watchOrderJSONEntryID(nextRaw, "encoded watch order "+key)
		if err != nil {
			return err
		}
		if _, duplicate := seen[id]; duplicate {
			return fmt.Errorf("watch order %q has duplicate output entry id %d", key, id)
		}
		seen[id] = struct{}{}
		previousRaw, exists := previousByID[id]
		if !exists {
			mergedItems = append(mergedItems, nextRaw)
			continue
		}
		previousEntry, err := decodeJSONObject(previousRaw, "existing watch order entry")
		if err != nil {
			return err
		}
		nextEntry, err := decodeJSONObject(nextRaw, "encoded watch order entry")
		if err != nil {
			return err
		}
		mergeUnknownJSONFields(previousEntry, nextEntry, watchOrderEntryJSONFields)
		merged, err := marshalRawJSONObject(nextEntry, "watch order entry")
		if err != nil {
			return err
		}
		mergedItems = append(mergedItems, merged)
	}
	itemsJSON, err := core.MarshalIndentFour(mergedItems, json.Deterministic(true))
	if err != nil {
		return err
	}
	nextRecord[itemsFieldName] = jsontext.Value(itemsJSON)
	return err
}

func watchOrderJSONEntryID(raw jsontext.Value, context string) (uint64, error) {
	var entry WatchOrderStoredEntry
	if err := json.Unmarshal(raw, &entry); err != nil {
		return 0, fmt.Errorf("decode %s entry id: %w", context, err)
	}
	return uint64(entry.ID), nil
}

func rawJSONArray(raw jsontext.Value, context string) ([]jsontext.Value, error) {
	if len(raw) == 0 || string(raw) == "null" {
		return nil, nil
	}
	var values []jsontext.Value
	if err := json.Unmarshal(raw, &values); err != nil {
		return nil, fmt.Errorf("decode %s: %w", context, err)
	}
	return values, nil
}

func decodeJSONObject(raw []byte, context string) (map[string]jsontext.Value, error) {
	var object map[string]jsontext.Value
	if err := json.Unmarshal(raw, &object); err != nil {
		return nil, fmt.Errorf("decode %s: %w", context, err)
	}
	if object == nil {
		return nil, fmt.Errorf("decode %s: expected object", context)
	}
	return object, nil
}

func decodeObjectField(object map[string]jsontext.Value, key, context string) (map[string]jsontext.Value, error) {
	raw, ok := object[key]
	if !ok {
		return nil, fmt.Errorf("decode %s: missing %q object", context, key)
	}
	return decodeJSONObject(raw, context+"."+key)
}

func marshalRawJSONObject(object map[string]jsontext.Value, context string) (jsontext.Value, error) {
	data, err := json.Marshal(object, json.Deterministic(true))
	if err != nil {
		return nil, fmt.Errorf("encode %s: %w", context, err)
	}
	return jsontext.Value(data), nil
}

func mergeUnknownJSONFields(previous, next map[string]jsontext.Value, known map[string]struct{}) {
	for key, value := range previous {
		if _, owned := known[key]; owned {
			continue
		}
		if _, exists := next[key]; !exists {
			next[key] = value.Clone()
		}
	}
}
