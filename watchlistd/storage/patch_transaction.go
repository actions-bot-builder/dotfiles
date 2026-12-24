// Applies a patch as one operation, with an idempotent operation id.

package storage

import (
	"context"
	"errors"
	"fmt"
	"strings"
	"time"
	"unicode/utf8"

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
)

const PatchOperationIDMaxRunes = 128

var (
	ErrInvalidItemPatch   = errors.New("invalid item patch")
	ErrInvalidOperationID = fmt.Errorf("operation_id must contain 1 to %d characters", PatchOperationIDMaxRunes)
)

type itemPatch struct {
	itemID      string
	operationID string
	fields      core.PatchItemPayload
}

func newItemPatch(id string, fields core.PatchItemPayload, operationID string) (itemPatch, error) {
	operationID = strings.TrimSpace(operationID)
	if operationID == "" || !utf8.ValidString(operationID) || utf8.RuneCountInString(operationID) > PatchOperationIDMaxRunes {
		return itemPatch{}, ErrInvalidOperationID
	}
	id, valid := core.CleanMediaID(id)
	if !valid {
		return itemPatch{}, fmt.Errorf("%w: invalid item id", ErrInvalidItemPatch)
	}
	if fields.Title != nil && strings.TrimSpace(*fields.Title) == "" {
		return itemPatch{}, fmt.Errorf("%w: title cannot be empty", ErrInvalidItemPatch)
	}
	// Only the video kinds can be flipped: a film a provider filed under TV, or
	// a show typed as a film. The other mediums need their own fields.
	if fields.Type != nil && *fields.Type != core.MediaTypeMovie && *fields.Type != core.MediaTypeTV {
		return itemPatch{}, fmt.Errorf("%w: type must be movie or tv", ErrInvalidItemPatch)
	}
	return itemPatch{itemID: id, operationID: operationID, fields: fields}, nil
}

// Every caller supplies a stable operation ID so a retry after a lost reply
// can be acknowledged without applying the edit again.
func PatchItemWithOperationID(id string, fields core.PatchItemPayload, operationID string) (*core.MediaItem, error) {
	patch, err := newItemPatch(id, fields, operationID)
	if err != nil {
		return nil, err
	}
	return core.WithStorageLockErr(func() (*core.MediaItem, error) {
		RefreshMutationCache()
		if err := RecoverPendingPatchLocked(); err != nil {
			return nil, fmt.Errorf("recover pending patch: %w", err)
		}
		store := core.CurrentEventStore()
		if store == nil {
			return nil, ErrEventStoreNotConfigured
		}
		return patch.Apply(store)
	})
}

type patchItemReader interface {
	LoadItem(context.Context, string) (*core.MediaItem, bool, error)
}

func loadItemForPatch(store patchItemReader, id string) (*core.MediaItem, error) {
	item, found, err := store.LoadItem(context.Background(), id)
	if err != nil {
		return nil, fmt.Errorf("load item %q for patch: %w", id, err)
	}
	if !found {
		return nil, nil
	}
	return item, nil
}

// Nil fields leave the item alone. A non-nil field can clear a value through
// its explicit zero, empty, or false value where the field supports clearing.
func applyPatchFields(item *core.MediaItem, patch core.PatchItemPayload) {
	if patch.Type != nil {
		applyMediaTypeOverride(item, *patch.Type)
	}
	if patch.Title != nil {
		item.Title = strings.TrimSpace(*patch.Title)
	}
	if patch.Creator != nil {
		item.Creator = core.TrimmedPointer(patch.Creator)
	}
	if patch.Notes != nil {
		item.Notes = core.TrimmedPointer(patch.Notes)
	}
	if patch.Tags != nil {
		item.Tags = core.CloneStringSlice(patch.Tags)
	}
	if patch.Synopsis != nil {
		item.Synopsis = core.CleanedPointer(patch.Synopsis, core.CleanHTMLSummary)
	}
	if patch.CoverURL != nil {
		item.CoverURL = core.TrimmedPointer(patch.CoverURL)
	}
	if patch.Progress != nil {
		if *patch.Progress == 0 {
			// Progress zero means "not started" for every other writer (ClearProgress,
			// SetProgress and the create merge). Keeping the completion mark would
			// report the item finished while it has no position at all.
			item.Progress = nil
			item.CompletedAt = nil
		} else {
			item.Progress = core.ClonePointer(patch.Progress)
		}
		markedAt := time.Now().UTC()
		item.ProgressUpdatedAt = &markedAt
	}
	if patch.TotalUnits != nil {
		if *patch.TotalUnits == 0 {
			item.TotalUnits = nil
		} else {
			item.TotalUnits = core.ClonePointer(patch.TotalUnits)
		}
	}
	if patch.UnitName != nil {
		item.UnitName = core.TrimmedPointer(patch.UnitName)
	}
	if patch.Status != nil {
		item.Status = core.TrimmedPointer(patch.Status)
	}
	if patch.TrackNextSeason != nil {
		if *patch.TrackNextSeason {
			item.TrackNextSeason = core.ClonePointer(patch.TrackNextSeason)
		} else {
			item.TrackNextSeason = nil
		}
	}
}

// applyMediaTypeOverride stores the user's medium and drops what only the old
// medium's provider owned. A show refreshed under the wrong medium carries a
// TVMaze id, air dates and a season count that describe another title; keeping
// them after the correction would keep painting that title's data.
func applyMediaTypeOverride(item *core.MediaItem, mediaType core.MediaType) {
	if item.Type == mediaType {
		return
	}
	item.Type = mediaType
	if mediaType != core.MediaTypeMovie {
		return
	}
	item.TvmazeID = nil
	item.Status = nil
	item.Synopsis = nil
	item.LastAirDate = nil
	item.NextReleaseDate = nil
	item.NextReleaseUnit = nil
	item.PremiereStartedSeason = nil
	item.PremiereStartedDate = nil
	item.Progress = nil
	item.ProgressUpdatedAt = nil
	item.TotalUnits = nil
}

func (patch itemPatch) Apply(store core.WatchlistStore) (*core.MediaItem, error) {
	fingerprint, err := patchFingerprint(patch.itemID, patch.fields)
	if err != nil {
		return nil, err
	}
	prior, found, err := EventOperationReceipt(store, patch.operationID)
	if err != nil {
		return nil, err
	}
	if found {
		return patch.acknowledgeRetry(store, fingerprint, prior)
	}
	current, err := loadItemForPatch(store, patch.itemID)
	if err != nil || current == nil {
		return nil, err
	}
	intent, err := patch.plan(store, *current, fingerprint)
	if err != nil {
		return nil, err
	}
	if err := WritePendingPatch(intent); err != nil {
		return nil, fmt.Errorf("prepare patch write-ahead intent: %w", err)
	}
	applied, err := completePendingPatch(store, intent)
	if err != nil {
		return nil, fmt.Errorf("complete patch transaction: %w", err)
	}
	if !applied {
		return nil, fmt.Errorf("%w: pending edit lost its baseline", core.ErrOperationIDReused)
	}
	return loadItemForPatch(store, patch.itemID)
}

func (patch itemPatch) acknowledgeRetry(store core.WatchlistStore, fingerprint, prior string) (*core.MediaItem, error) {
	if prior != fingerprint {
		legacy, err := matchesLegacyClearReceipt(store, prior, patch.operationID, patch.itemID, patch.fields)
		if err != nil {
			return nil, err
		}
		if !legacy {
			return nil, fmt.Errorf("%w: %q", core.ErrOperationIDReused, patch.operationID)
		}
	}
	intent := PendingPatchTransaction{
		OperationID: patch.operationID, Fingerprint: prior, ItemID: patch.itemID, Patch: patch.fields,
	}
	if err := applyLocalPatchOnce(intent); err != nil {
		return nil, err
	}
	if err := syncTagSuppressionsFromState(store, patch.itemID); err != nil {
		return nil, err
	}
	current, err := loadItemForPatch(store, patch.itemID)
	if err != nil || current != nil {
		return current, err
	}
	// The edit was accepted even if the item has since been removed.
	return &core.MediaItem{ID: patch.itemID}, nil
}

func (patch itemPatch) plan(store core.WatchlistStore, current core.MediaItem, fingerprint string) (PendingPatchTransaction, error) {
	item := core.CloneMediaItem(current)
	applyPatchFields(&item, patch.fields)

	var tagSuppressions *[]string
	if patch.fields.Tags != nil {
		suppressed, err := store.TagOverridesAfter(context.Background(), patch.itemID, current.Tags, item.Tags)
		if err != nil {
			return PendingPatchTransaction{}, fmt.Errorf("calculate tag suppressions: %w", err)
		}
		tagSuppressions = &suppressed
	}
	event, err := BuildItemEventWithEffects(&current, item, patch.operationID, fingerprint, tagSuppressions)
	if err != nil {
		return PendingPatchTransaction{}, err
	}
	if err := core.ApplyManualPatchMetadata(&event, patch.fields, item); err != nil {
		return PendingPatchTransaction{}, err
	}
	eventID, err := core.NewEventID()
	if err != nil {
		return PendingPatchTransaction{}, fmt.Errorf("generate patch event id: %w", err)
	}
	event.ID = eventID
	if err := store.ValidatePendingEventSize(event); err != nil {
		return PendingPatchTransaction{}, fmt.Errorf("%w: %w", ErrInvalidItemPatch, err)
	}
	intent := PendingPatchTransaction{
		OperationID:      patch.operationID,
		Fingerprint:      fingerprint,
		ItemID:           patch.itemID,
		Patch:            patch.fields,
		Event:            event,
		MediaTypeChanged: patch.fields.Type != nil && *patch.fields.Type != current.Type,
	}
	if patch.fields.Progress != nil {
		baseline := PatchProgressState(&current)
		intent.ProgressBaseline = &baseline
	}
	return intent, nil
}
