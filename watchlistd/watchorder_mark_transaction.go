// Marks a linked entry watched as one recoverable transaction.

package watchlist

import (
	"crypto/sha256"
	"encoding/hex"
	"encoding/json/v2"
	"errors"
	"time"
)

// linkedMarkOperationPrefix namespaces linked-row mark operation ids so their
// receipts cannot collide with client patch operation ids.
const linkedMarkOperationPrefix = "linked-mark:"

type pendingLinkedRow struct {
	OwnerID string `json:"owner_id"`
	EntryID uint64 `json:"entry_id"`
	Digest  string `json:"digest"`
}

func linkedRowDigest(record WatchOrderRecord, entry WatchOrderStoredEntry) (string, error) {
	value := struct {
		Entry  WatchOrderStoredEntry
		Season int
	}{watchOrderEntryWithOverrides(record, entry), BuildWatchOrderSeasons(record).unitForEntry(entry)}
	data, err := json.Marshal(value, json.Deterministic(true))
	if err != nil {
		return "", err
	}
	digest := sha256.Sum256(data)
	return hex.EncodeToString(digest[:]), nil
}

func (row pendingLinkedRow) match(orders map[string]WatchOrderRecord) (string, int, error) {
	record, key, found := FindWatchOrderRecord(orders, row.OwnerID, 0, "")
	if !found {
		return "", -1, nil
	}
	for index, entry := range record.Items {
		if uint64(entry.ID) != row.EntryID {
			continue
		}
		digest, err := linkedRowDigest(record, entry)
		if err != nil || digest != row.Digest {
			return "", -1, err
		}
		return key, index, nil
	}
	return "", -1, nil
}

func pendingLinkedRowMatches(row pendingLinkedRow, targetID string) (bool, error) {
	orders, err := LoadWatchOrders(getBaseDir())
	if err != nil {
		return false, err
	}
	key, index, err := row.match(orders)
	if err != nil || index < 0 {
		return false, err
	}
	record := orders[key]
	entry := watchOrderEntryWithOverrides(record, record.Items[index])
	media, err := loadItemsLocked()
	if err != nil {
		return false, err
	}
	target, linked := watchOrderEntryLink(record, entry, watchOrderItemsByID(media), media)
	return linked && cleanID(target.ID) == targetID, nil
}

// The caller holds the root lock. Repair only the row used to plan this mark,
// so an imported relink or a later edit keeps its own row state.
func clearPendingLinkedRow(row pendingLinkedRow) error {
	watchOrderFileMu.Lock()
	defer watchOrderFileMu.Unlock()
	baseDir := getBaseDir()
	orders, err := loadWatchOrdersLocked(baseDir)
	if err != nil {
		return err
	}
	key, index, err := row.match(orders)
	if err != nil || index < 0 {
		return err
	}
	record := orders[key]
	if !record.Items[index].Seen {
		return nil
	}
	record.Items[index].Seen = false
	return saveWatchOrdersLocked(baseDir, orders)
}

func markLinkedProgressLocked(ownerID string, record WatchOrderRecord, entry WatchOrderStoredEntry, target MediaItem,
	mutate func(*MediaItem) (eventPayloadData, error),
) error {
	digest, err := linkedRowDigest(record, entry)
	if err != nil {
		return err
	}
	baseline := patchProgressState(&target)
	payload, err := mutate(&target)
	if err != nil {
		return err
	}
	id, err := newEventID()
	if err != nil {
		return err
	}
	operationID := linkedMarkOperationPrefix + id
	intent := pendingPatchTransaction{
		OperationID: operationID, Fingerprint: digest, ItemID: cleanID(target.ID),
		Event: Event{
			ID: id, OperationID: operationID, Fingerprint: digest, ItemID: cleanID(target.ID),
			Type: EventItemProgressSet, Timestamp: time.Now().UTC(), Payload: payload,
		},
		ProgressBaseline: &baseline,
		LinkedRow:        &pendingLinkedRow{OwnerID: ownerID, EntryID: uint64(entry.ID), Digest: digest},
	}
	if err := writePendingPatch(intent); err != nil {
		return err
	}
	if err := recoverPendingPatchLocked(); err != nil {
		return err
	}
	store := currentEventStore()
	if store == nil {
		return errEventStoreNotConfigured
	}
	prior, found, err := eventOperationReceipt(store, operationID)
	if err != nil {
		return err
	}
	if !found || prior != digest {
		return errors.New("linked mark lost its baseline")
	}
	return nil
}
