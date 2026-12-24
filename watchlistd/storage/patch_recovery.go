// Recovers or quarantines an interrupted patch transaction.

package storage

import (
	"context"
	"encoding/json/v2"
	"errors"
	"fmt"
	"log/slog"
	"os"
	"path/filepath"
	"slices"
	"time"

	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray"
	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	"github.com/samber/lo"
)

type PendingLinkedRow struct {
	OwnerID string `json:"owner_id"`
	EntryID uint64 `json:"entry_id"`
	Digest  string `json:"digest"`
}

type PendingPatchTransaction struct {
	OperationID      string                 `json:"operation_id"`
	Fingerprint      string                 `json:"fingerprint"`
	ItemID           string                 `json:"item_id"`
	Patch            core.PatchItemPayload  `json:"patch"`
	Event            core.Event             `json:"event"`
	ProgressBaseline *patchProgressBaseline `json:"progress_baseline,omitzero"`
	LinkedRow        *PendingLinkedRow      `json:"linked_row,omitzero"`
	// The patch corrects the item's medium, so the provider entry describing the
	// old medium has to be forgotten once the event commits.
	MediaTypeChanged bool `json:"media_type_changed,omitzero"`
}

func (intent PendingPatchTransaction) validate() error {
	if intent.OperationID == "" || intent.Fingerprint == "" || core.CleanID(intent.ItemID) == "" ||
		intent.Event.OperationID != intent.OperationID || intent.Event.Fingerprint != intent.Fingerprint ||
		core.CleanID(intent.Event.ItemID) != core.CleanID(intent.ItemID) || intent.Event.ID == "" {
		return errors.New("patch write-ahead intent is incomplete")
	}
	return nil
}

const rejectedPatchPrefix = "rejected:"

type patchProgressBaseline struct {
	Progress   uint32    `json:"progress"`
	MarkedAt   time.Time `json:"marked_at"`
	CompleteAt time.Time `json:"completed_at"`
}

func PatchProgressState(item *core.MediaItem) patchProgressBaseline {
	if item == nil {
		return patchProgressBaseline{}
	}
	return patchProgressBaseline{
		Progress:   lo.FromPtr(item.Progress),
		MarkedAt:   lo.FromPtr(item.ProgressUpdatedAt).UTC(),
		CompleteAt: lo.FromPtr(item.CompletedAt).UTC(),
	}
}

func hasLocalPatchFields(patch core.PatchItemPayload) bool {
	return patch.Collection != nil || patch.LastRead != nil || patch.PosterStatus != nil || patch.KindleIgnored != nil
}

func applyLocalPatchOnce(intent PendingPatchTransaction) error {
	if !hasLocalPatchFields(intent.Patch) {
		return nil
	}
	baseDir := core.GetBaseDir()
	state := LoadLocalState(baseDir)
	if previous, found := state.AppliedOperations[intent.OperationID]; found {
		if previous != intent.Fingerprint {
			return fmt.Errorf("%w: local receipt for %q has a different payload", core.ErrOperationIDReused, intent.OperationID)
		}
		return nil
	}
	applyLocalPatch(&state, intent.ItemID, intent.Patch)
	if state.AppliedOperations == nil {
		state.AppliedOperations = make(map[string]string)
	}
	state.AppliedOperations[intent.OperationID] = intent.Fingerprint
	return SaveLocalState(baseDir, state)
}

// Mirror fields the TVMaze sidecar would otherwise overlay on reload.
func applyDerivedMetadataOnce(store core.WatchlistStore, intent PendingPatchTransaction) error {
	if intent.MediaTypeChanged {
		// The old medium's provider owned these fields; leaving its entry behind
		// would lay the seasons and air dates it describes back over the corrected
		// item on the next load.
		if err := forgetDerivedMetadata(store, intent.ItemID); err != nil {
			return fmt.Errorf("forget derived metadata after a medium change: %w", err)
		}
	}
	patch := intent.Patch
	linkedProgress := intent.LinkedRow != nil && intent.Event.Type == core.EventItemProgressSet
	if patch.Status == nil && patch.TotalUnits == nil && patch.Synopsis == nil && !linkedProgress {
		return nil
	}
	item, err := loadItemForPatch(store, core.CleanID(intent.ItemID))
	if err != nil {
		return err
	}
	if item == nil || !derivedMetadataTracked(*item) {
		// Deleted while the intent waited, or nothing the overlay can revert.
		return nil
	}
	if linkedProgress {
		if core.PayloadClearsField(intent.Event.Payload[core.EventPremiereSeasonKey]) {
			item.PremiereStartedSeason = nil
		}
		if core.PayloadClearsField(intent.Event.Payload[core.EventPremiereDateKey]) {
			item.PremiereStartedDate = nil
		}
	}
	// LoadItem overlays the latest journal-owned values over the provider
	// sidecar, including edits committed after this intent.
	return store.SaveDerivedMetadata(context.Background(), *item)
}

func applyTagSuppressions(store patchReceiptReader, event core.Event) error {
	raw, found := event.Payload[core.EventTagSuppressionsKey]
	if !found {
		return nil
	}
	var tags []string
	if err := json.Unmarshal(raw, &tags); err != nil {
		return fmt.Errorf("decode pending tag suppressions: %w", err)
	}
	return syncTagSuppressionsFromState(store, event.ItemID)
}

func ReadPendingPatch() (*PendingPatchTransaction, error) {
	data, err := os.ReadFile(PatchWALPath())
	if errors.Is(err, os.ErrNotExist) {
		return nil, nil
	}
	if err != nil {
		return nil, err
	}
	var intent PendingPatchTransaction
	if err := json.Unmarshal(data, &intent); err != nil {
		return nil, fmt.Errorf("decode patch write-ahead intent: %w", err)
	}
	if err := intent.validate(); err != nil {
		return nil, err
	}
	return &intent, nil
}

func WritePendingPatch(intent PendingPatchTransaction) error {
	if err := intent.validate(); err != nil {
		return err
	}
	data, err := json.Marshal(intent, json.Deterministic(true))
	if err != nil {
		return fmt.Errorf("encode patch write-ahead intent: %w", err)
	}
	return core.WriteFileAtomicInDir(PatchWALPath(), append(data, '\n'), 0o700, 0o600)
}

func clearPendingPatch() error {
	path := PatchWALPath()
	if err := os.Remove(path); err != nil && !errors.Is(err, os.ErrNotExist) {
		return err
	}
	return syncDirectories(LocalStateDir())
}

// recoverPendingPatchLocked always rolls an intent forward. The caller holds
// the existing storage-root lock, which serializes it with MyMedia's mutations
// and daemon refreshes.
func RecoverPendingPatchLocked() error {
	intent, err := ReadPendingPatch()
	if err != nil {
		// An intent this build cannot decode can never be rolled forward, and
		// keeping it would answer every later mutation with the same error. The
		// client that sent it never saw a success, so its outbox resends the
		// edit; the bytes stay in the recovery directory for a human.
		recoveryPath, quarantineErr := omnitray.QuarantineFile(PatchWALPath(),
			filepath.Join(LocalStateDir(), LocalStateRecoveryDirName), "patch_wal", ".json")
		if quarantineErr != nil {
			reportCurrentStorageIssue(context.Background(), core.JobPatchRecovery,
				fmt.Errorf("preserving unreadable patch write-ahead intent failed: %w; original decode error: %w", quarantineErr, err))
			return fmt.Errorf("preserve unreadable patch write-ahead intent: %w; %w", quarantineErr, err)
		}
		reportCurrentStorageIssue(context.Background(), core.JobPatchRecovery,
			fmt.Errorf("unreadable patch write-ahead intent was quarantined at %s; the edit could not be recovered automatically: %w", recoveryPath, err))
		slog.Error("Watchlist: quarantined unreadable patch write-ahead intent",
			"recovery", recoveryPath, "error", err)
		return nil
	}
	if intent == nil {
		return nil
	}
	store := core.CurrentEventStore()
	if store == nil {
		return ErrEventStoreNotConfigured
	}
	_, err = completePendingPatch(store, *intent)
	if err != nil && !errors.Is(err, core.ErrOperationIDReused) {
		reportCurrentStorageIssue(context.Background(), core.JobPatchRecovery,
			fmt.Errorf("pending watchlist edit could not be recovered automatically: %w", err))
	}
	return err
}

func completePendingPatch(store core.WatchlistStore, intent PendingPatchTransaction) (bool, error) {
	prior, found, err := EventOperationReceipt(store, intent.OperationID)
	if err != nil {
		return false, fmt.Errorf("check patch operation receipt: %w", err)
	}
	if found && prior == rejectedPatchPrefix+intent.Fingerprint {
		return false, clearPendingPatch()
	}
	if found && prior != intent.Fingerprint {
		return false, fmt.Errorf("%w: %q", core.ErrOperationIDReused, intent.OperationID)
	}
	if !found {
		matches, err := pendingPatchMatches(store, intent)
		if err != nil {
			return false, err
		}
		if !matches {
			return false, rejectPendingPatch(store, intent)
		}
		if err := appendPendingPatchEvent(store, intent); err != nil {
			if errors.Is(err, ErrEventLineTooLarge) {
				return false, rejectPendingPatch(store, intent)
			}
			return false, fmt.Errorf("append patch intent event: %w", err)
		}
	}

	if err := publishPatchEffects(store, intent); err != nil {
		return false, err
	}
	return true, nil
}

func pendingPatchMatches(store patchItemReader, intent PendingPatchTransaction) (bool, error) {
	if intent.ProgressBaseline != nil || intent.Patch.Progress != nil {
		current, err := loadItemForPatch(store, intent.ItemID)
		if err != nil || current == nil {
			return false, err
		}
		progress := PatchProgressState(current)
		if intent.ProgressBaseline != nil {
			if progress != *intent.ProgressBaseline {
				return false, nil
			}
		} else if !progress.MarkedAt.Before(intent.Event.Timestamp) {
			// Older intents recorded only the event timestamp.
			return false, nil
		}
	}
	if intent.LinkedRow != nil {
		return pendingLinkedRowMatchesHook(*intent.LinkedRow, intent.ItemID)
	}
	return true, nil
}

type patchCommitStore interface {
	eventAppender
	patchReceiptReader
}

func appendPendingPatchEvent(store patchCommitStore, intent PendingPatchTransaction) error {
	err := appendEventRecord(store, intent.Event)
	if !eventAppendMayHaveCommitted(err) {
		return err
	}
	prior, found, receiptErr := EventOperationReceipt(store, intent.OperationID)
	if receiptErr == nil && found && prior == intent.Fingerprint {
		return nil
	}
	return err
}

func rejectPendingPatch(store eventAppender, intent PendingPatchTransaction) error {
	// Reserve the operation ID so that a later outbox retry can't republish
	// the edit that lost its baseline.
	if err := appendEventRecord(store, core.Event{
		Type: core.EventPatchReceipt, ItemID: intent.ItemID, OperationID: intent.OperationID,
		Fingerprint: rejectedPatchPrefix + intent.Fingerprint,
	}); err != nil {
		return err
	}
	return clearPendingPatch()
}

func publishPatchEffects(store core.WatchlistStore, intent PendingPatchTransaction) error {
	// The synced journal append is the commit point. Only after its operation
	// receipt is durable may either sidecar become externally visible.
	if err := applyLocalPatchOnce(intent); err != nil {
		return fmt.Errorf("apply machine-local patch intent: %w", err)
	}
	if err := applyTagSuppressions(store, intent.Event); err != nil {
		return fmt.Errorf("apply shared tag suppression intent: %w", err)
	}
	if err := applyDerivedMetadataOnce(store, intent); err != nil {
		return fmt.Errorf("apply shared provider metadata intent: %w", err)
	}
	if intent.LinkedRow != nil {
		if err := clearPendingLinkedRowHook(*intent.LinkedRow); err != nil {
			return fmt.Errorf("finish linked watch order mark: %w", err)
		}
	}
	if err := clearPendingPatch(); err != nil {
		return fmt.Errorf("clear completed patch intent: %w", err)
	}
	return nil
}

func syncTagSuppressionsFromState(store patchReceiptReader, id string) error {
	if store == nil {
		return ErrEventStoreNotConfigured
	}
	state, err := store.LoadState(context.Background())
	if err != nil {
		return err
	}
	tags, found := state.TagSuppressions[core.CleanID(id)]
	if !found {
		return nil
	}
	if saver, ok := store.(interface {
		SetTagOverrides(context.Context, string, []string) error
	}); ok {
		return saver.SetTagOverrides(context.Background(), id, slices.Clone(tags))
	}
	return nil
}
