// Marks a linked entry watched as one recoverable transaction.

package watchorder

import (
	"crypto/sha256"
	"encoding/hex"
	"encoding/json/v2"
	"errors"
	"time"

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	storage "github.com/actions-bot-builder/dotfiles/watchlistd/storage"
)

// linkedMarkOperationPrefix namespaces linked-row mark operation ids so their
// receipts cannot collide with client patch operation ids.
const linkedMarkOperationPrefix = "linked-mark:"

func linkedRowDigest(record WatchOrderRecord, entry WatchOrderStoredEntry) (string, error) {
	value := struct {
		Entry  WatchOrderStoredEntry
		Season int
	}{WatchOrderEntryWithOverrides(record, entry), BuildWatchOrderSeasons(record).UnitForEntry(entry)}
	data, err := json.Marshal(value, json.Deterministic(true))
	if err != nil {
		return "", err
	}
	digest := sha256.Sum256(data)
	return hex.EncodeToString(digest[:]), nil
}

func pendingLinkedRowMatch(row storage.PendingLinkedRow, orders map[string]WatchOrderRecord) (string, int, error) {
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

func PendingLinkedRowMatches(row storage.PendingLinkedRow, targetID string) (bool, error) {
	orders, err := LoadWatchOrders(core.GetBaseDir())
	if err != nil {
		return false, err
	}
	key, index, err := pendingLinkedRowMatch(row, orders)
	if err != nil || index < 0 {
		return false, err
	}
	record := orders[key]
	entry := WatchOrderEntryWithOverrides(record, record.Items[index])
	media, err := storage.LoadItemsLocked()
	if err != nil {
		return false, err
	}
	target, linked := WatchOrderEntryLink(record, entry, WatchOrderItemsByID(media), media)
	return linked && core.CleanID(target.ID) == targetID, nil
}

// The caller holds the root lock. Repair only the row used to plan this mark,
// so an imported relink or a later edit keeps its own row state.
func ClearPendingLinkedRow(row storage.PendingLinkedRow) error {
	WatchOrderFileMu.Lock()
	defer WatchOrderFileMu.Unlock()
	baseDir := core.GetBaseDir()
	orders, err := LoadWatchOrdersLocked(baseDir)
	if err != nil {
		return err
	}
	key, index, err := pendingLinkedRowMatch(row, orders)
	if err != nil || index < 0 {
		return err
	}
	record := orders[key]
	if !record.Items[index].Seen {
		return nil
	}
	record.Items[index].Seen = false
	return SaveWatchOrdersLocked(baseDir, orders)
}

func MarkLinkedProgressLocked(ownerID string, record WatchOrderRecord, entry WatchOrderStoredEntry, target core.MediaItem,
	mutate func(*core.MediaItem) (core.EventPayloadData, error),
) error {
	digest, err := linkedRowDigest(record, entry)
	if err != nil {
		return err
	}
	baseline := storage.PatchProgressState(&target)
	payload, err := mutate(&target)
	if err != nil {
		return err
	}
	id, err := core.NewEventID()
	if err != nil {
		return err
	}
	operationID := linkedMarkOperationPrefix + id
	intent := storage.PendingPatchTransaction{
		OperationID: operationID, Fingerprint: digest, ItemID: core.CleanID(target.ID),
		Event: core.Event{
			ID: id, OperationID: operationID, Fingerprint: digest, ItemID: core.CleanID(target.ID),
			Type: core.EventItemProgressSet, Timestamp: time.Now().UTC(), Payload: payload,
		},
		ProgressBaseline: &baseline,
		LinkedRow:        &storage.PendingLinkedRow{OwnerID: ownerID, EntryID: uint64(entry.ID), Digest: digest},
	}
	if err := storage.WritePendingPatch(intent); err != nil {
		return err
	}
	if err := storage.RecoverPendingPatchLocked(); err != nil {
		return err
	}
	store := core.CurrentEventStore()
	if store == nil {
		return storage.ErrEventStoreNotConfigured
	}
	prior, found, err := storage.EventOperationReceipt(store, operationID)
	if err != nil {
		return err
	}
	if !found || prior != digest {
		return errors.New("linked mark lost its baseline")
	}
	return nil
}
