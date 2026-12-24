// Merges duplicate watch-order records for the same show.

package watchorder

import (
	"cmp"
	"fmt"
	"maps"
	"slices"
	"strconv"
	"strings"
)

func PruneDuplicateWatchOrders(orders map[string]WatchOrderRecord) (map[string]WatchOrderRecord, error) {
	if len(orders) < 2 {
		return orders, nil
	}
	// The record filed under the show's watchlist id is the current one; an
	// "al:<id>" key only exists because its record had no watchlist id yet.
	rank := func(key string) int {
		record := orders[key]
		if strings.TrimSpace(record.WatchlistID) == "" {
			return 2
		}
		if strings.EqualFold(key, RecordKey(record)) {
			return 0
		}
		return 1
	}
	keys := slices.Sorted(maps.Keys(orders))
	slices.SortStableFunc(keys, func(a, b string) int {
		return cmp.Or(cmp.Compare(rank(a), rank(b)), strings.Compare(a, b))
	})
	kept := make([]string, 0, len(keys))
	for _, key := range keys {
		duplicateOf := ""
		for _, keptKey := range kept {
			if SameWatchOrderShow(orders[keptKey], orders[key]) {
				duplicateOf = keptKey
				break
			}
		}
		if duplicateOf != "" {
			merged, err := mergeDuplicateWatchOrder(orders[duplicateOf], orders[key])
			if err != nil {
				return nil, fmt.Errorf("records %q and %q: %w", duplicateOf, key, err)
			}
			orders[duplicateOf] = merged
			delete(orders, key)
			continue
		}
		kept = append(kept, key)
	}
	return orders, nil
}

func mergeDuplicateWatchOrder(kept, dropped WatchOrderRecord) (WatchOrderRecord, error) {
	base, other := kept, dropped
	if dropped.LastCheckedAt != nil &&
		(kept.LastCheckedAt == nil || dropped.LastCheckedAt.After(*kept.LastCheckedAt)) {
		base, other = dropped, kept
	}
	if base.WatchlistID == "" {
		base.WatchlistID = other.WatchlistID
	}
	base.Overrides = mergeDuplicateWatchOrderOverrides(base.Overrides, other.Overrides)
	base.ManualOrder = kept.ManualOrder || dropped.ManualOrder

	var manualSequence *WatchOrderRecord
	switch {
	case kept.ManualOrder && dropped.ManualOrder:
		conflict, err := conflictingManualWatchOrderSequences(kept.Items, dropped.Items)
		if err != nil {
			return WatchOrderRecord{}, err
		}
		if conflict {
			return WatchOrderRecord{}, fmt.Errorf("conflicting manual watch orders require reconciliation")
		}
		manualSequence = &base
	case kept.ManualOrder:
		manualSequence = &kept
	case dropped.ManualOrder:
		manualSequence = &dropped
	}

	items, err := mergeDuplicateWatchOrderItems(base.Items, other.Items, manualSequence, base.Overrides)
	if err != nil {
		return WatchOrderRecord{}, err
	}
	base.Items = items
	return base, nil
}

func mergeDuplicateWatchOrderOverrides(preferred, other map[string]map[WatchOrderOverrideField]string) map[string]map[WatchOrderOverrideField]string {
	if len(preferred) == 0 && len(other) == 0 {
		return preferred
	}
	merged := make(map[string]map[WatchOrderOverrideField]string, len(preferred)+len(other))
	for entryID, fields := range preferred {
		merged[entryID] = make(map[WatchOrderOverrideField]string, len(fields))
		for field, value := range fields {
			merged[entryID][field] = value
		}
	}
	for entryID, fields := range other {
		if merged[entryID] == nil {
			merged[entryID] = make(map[WatchOrderOverrideField]string, len(fields))
		}
		for field, value := range fields {
			if _, exists := merged[entryID][field]; !exists {
				merged[entryID][field] = value
			}
		}
	}
	return merged
}

func conflictingManualWatchOrderSequences(left, right []WatchOrderStoredEntry) (bool, error) {
	leftPositions, err := watchOrderEntryPositions(left)
	if err != nil {
		return false, err
	}
	if _, err := watchOrderEntryPositions(right); err != nil {
		return false, err
	}
	lastPosition := -1
	for _, entry := range right {
		position, shared := leftPositions[uint64(entry.ID)]
		if !shared {
			continue
		}
		if position < lastPosition {
			return true, nil
		}
		lastPosition = position
	}
	return false, nil
}

func watchOrderEntryPositions(entries []WatchOrderStoredEntry) (map[uint64]int, error) {
	positions := make(map[uint64]int, len(entries))
	for index, entry := range entries {
		id := uint64(entry.ID)
		if _, duplicate := positions[id]; duplicate {
			return nil, fmt.Errorf("duplicate watch-order entry id %d", id)
		}
		positions[id] = index
	}
	return positions, nil
}

func mergeDuplicateWatchOrderItems(base, other []WatchOrderStoredEntry,
	manualSequence *WatchOrderRecord, overrides map[string]map[WatchOrderOverrideField]string) ([]WatchOrderStoredEntry, error) {
	baseByID, err := watchOrderEntriesByID(base)
	if err != nil {
		return nil, err
	}
	otherByID, err := watchOrderEntriesByID(other)
	if err != nil {
		return nil, err
	}

	items := make([]WatchOrderStoredEntry, 0, len(base)+len(other))
	added := make(map[uint64]struct{}, len(base)+len(other))
	appendID := func(id uint64, retainManualRow bool) {
		if _, exists := added[id]; exists {
			return
		}
		baseEntry, inBase := baseByID[id]
		otherEntry, inOther := otherByID[id]
		if !inBase && !inOther {
			return
		}
		entry := baseEntry
		if !inBase {
			entry = otherEntry
		}
		if inBase && inOther {
			entry.Seen = baseEntry.Seen || otherEntry.Seen
			if strings.TrimSpace(entry.LinkedWatchlistID) == "" {
				entry.LinkedWatchlistID = otherEntry.LinkedWatchlistID
			}
		}
		if !inBase && !retainManualRow && !watchOrderEntryHasUserState(entry, overrides) {
			return
		}
		added[id] = struct{}{}
		items = append(items, entry)
	}

	if manualSequence != nil {
		for _, entry := range manualSequence.Items {
			appendID(uint64(entry.ID), true)
		}
	}
	for _, entry := range base {
		appendID(uint64(entry.ID), false)
	}
	for _, entry := range other {
		appendID(uint64(entry.ID), false)
	}
	return items, nil
}

func watchOrderEntriesByID(entries []WatchOrderStoredEntry) (map[uint64]WatchOrderStoredEntry, error) {
	byID := make(map[uint64]WatchOrderStoredEntry, len(entries))
	for _, entry := range entries {
		id := uint64(entry.ID)
		if _, duplicate := byID[id]; duplicate {
			return nil, fmt.Errorf("duplicate watch-order entry id %d", id)
		}
		byID[id] = entry
	}
	return byID, nil
}

func watchOrderEntryHasUserState(entry WatchOrderStoredEntry,
	overrides map[string]map[WatchOrderOverrideField]string) bool {
	if entry.Seen || strings.TrimSpace(entry.LinkedWatchlistID) != "" {
		return true
	}
	return len(overrides[strconv.FormatUint(uint64(entry.ID), 10)]) > 0
}
