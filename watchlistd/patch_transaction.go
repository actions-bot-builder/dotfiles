// Applies a patch as one operation, with an idempotent operation id.

package watchlist

import (
	"context"
	"errors"
	"fmt"
	"strings"
	"time"
	"unicode/utf8"
)

const patchOperationIDMaxRunes = 128

var (
	errInvalidItemPatch   = errors.New("invalid item patch")
	errInvalidOperationID = fmt.Errorf("operation_id must contain 1 to %d characters", patchOperationIDMaxRunes)
)

type itemPatch struct {
	itemID      string
	operationID string
	fields      PatchItemPayload
}

func newItemPatch(id string, fields PatchItemPayload, operationID string) (itemPatch, error) {
	operationID = strings.TrimSpace(operationID)
	if operationID == "" || !utf8.ValidString(operationID) || utf8.RuneCountInString(operationID) > patchOperationIDMaxRunes {
		return itemPatch{}, errInvalidOperationID
	}
	id, valid := cleanMediaID(id)
	if !valid {
		return itemPatch{}, fmt.Errorf("%w: invalid item id", errInvalidItemPatch)
	}
	if fields.Title != nil && strings.TrimSpace(*fields.Title) == "" {
		return itemPatch{}, fmt.Errorf("%w: title cannot be empty", errInvalidItemPatch)
	}
	// Only the video kinds can be flipped: a film a provider filed under TV, or
	// a show typed as a film. The other mediums need their own fields.
	if fields.Type != nil && *fields.Type != MediaTypeMovie && *fields.Type != MediaTypeTV {
		return itemPatch{}, fmt.Errorf("%w: type must be movie or tv", errInvalidItemPatch)
	}
	return itemPatch{itemID: id, operationID: operationID, fields: fields}, nil
}

// Every caller supplies a stable operation ID so a retry after a lost reply
// can be acknowledged without applying the edit again.
func PatchItemWithOperationID(id string, fields PatchItemPayload, operationID string) (*MediaItem, error) {
	patch, err := newItemPatch(id, fields, operationID)
	if err != nil {
		return nil, err
	}
	return withStorageLockErr(func() (*MediaItem, error) {
		refreshMutationCache()
		if err := recoverPendingPatchLocked(); err != nil {
			return nil, fmt.Errorf("recover pending patch: %w", err)
		}
		store := currentEventStore()
		if store == nil {
			return nil, errEventStoreNotConfigured
		}
		return patch.apply(store)
	})
}

type patchItemReader interface {
	LoadItem(context.Context, string) (*MediaItem, bool, error)
}

func loadItemForPatch(store patchItemReader, id string) (*MediaItem, error) {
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
func applyPatchFields(item *MediaItem, patch PatchItemPayload) {
	if patch.Type != nil {
		applyMediaTypeOverride(item, *patch.Type)
	}
	if patch.Title != nil {
		item.Title = strings.TrimSpace(*patch.Title)
	}
	if patch.Creator != nil {
		item.Creator = trimmedPointer(patch.Creator)
	}
	if patch.Notes != nil {
		item.Notes = trimmedPointer(patch.Notes)
	}
	if patch.Tags != nil {
		item.Tags = cloneStringSlice(patch.Tags)
	}
	if patch.Synopsis != nil {
		item.Synopsis = cleanedPointer(patch.Synopsis, cleanHTMLSummary)
	}
	if patch.CoverURL != nil {
		item.CoverURL = trimmedPointer(patch.CoverURL)
	}
	if patch.Progress != nil {
		if *patch.Progress == 0 {
			// Progress zero means "not started" for every other writer (ClearProgress,
			// SetProgress and the create merge). Keeping the completion mark would
			// report the item finished while it has no position at all.
			item.Progress = nil
			item.CompletedAt = nil
		} else {
			item.Progress = clonePointer(patch.Progress)
		}
		markedAt := time.Now().UTC()
		item.ProgressUpdatedAt = &markedAt
	}
	if patch.TotalUnits != nil {
		if *patch.TotalUnits == 0 {
			item.TotalUnits = nil
		} else {
			item.TotalUnits = clonePointer(patch.TotalUnits)
		}
	}
	if patch.UnitName != nil {
		item.UnitName = trimmedPointer(patch.UnitName)
	}
	if patch.Status != nil {
		item.Status = trimmedPointer(patch.Status)
	}
	if patch.TrackNextSeason != nil {
		if *patch.TrackNextSeason {
			item.TrackNextSeason = clonePointer(patch.TrackNextSeason)
		} else {
			item.TrackNextSeason = nil
		}
	}
}

// applyMediaTypeOverride stores the user's medium and drops what only the old
// medium's provider owned. A show refreshed under the wrong medium carries a
// TVMaze id, air dates and a season count that describe another title; keeping
// them after the correction would keep painting that title's data.
func applyMediaTypeOverride(item *MediaItem, mediaType MediaType) {
	if item.Type == mediaType {
		return
	}
	item.Type = mediaType
	if mediaType != MediaTypeMovie {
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

func (patch itemPatch) apply(store WatchlistStore) (*MediaItem, error) {
	fingerprint, err := patchFingerprint(patch.itemID, patch.fields)
	if err != nil {
		return nil, err
	}
	prior, found, err := eventOperationReceipt(store, patch.operationID)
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
	if err := writePendingPatch(intent); err != nil {
		return nil, fmt.Errorf("prepare patch write-ahead intent: %w", err)
	}
	applied, err := completePendingPatch(store, intent)
	if err != nil {
		return nil, fmt.Errorf("complete patch transaction: %w", err)
	}
	if !applied {
		return nil, fmt.Errorf("%w: pending edit lost its baseline", errOperationIDReused)
	}
	return loadItemForPatch(store, patch.itemID)
}

func (patch itemPatch) acknowledgeRetry(store WatchlistStore, fingerprint, prior string) (*MediaItem, error) {
	if prior != fingerprint {
		legacy, err := matchesLegacyClearReceipt(store, prior, patch.operationID, patch.itemID, patch.fields)
		if err != nil {
			return nil, err
		}
		if !legacy {
			return nil, fmt.Errorf("%w: %q", errOperationIDReused, patch.operationID)
		}
	}
	intent := pendingPatchTransaction{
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
	return &MediaItem{ID: patch.itemID}, nil
}

func (patch itemPatch) plan(store WatchlistStore, current MediaItem, fingerprint string) (pendingPatchTransaction, error) {
	item := cloneMediaItem(current)
	applyPatchFields(&item, patch.fields)

	var tagSuppressions *[]string
	if patch.fields.Tags != nil {
		suppressed, err := store.TagOverridesAfter(context.Background(), patch.itemID, current.Tags, item.Tags)
		if err != nil {
			return pendingPatchTransaction{}, fmt.Errorf("calculate tag suppressions: %w", err)
		}
		tagSuppressions = &suppressed
	}
	event, err := buildItemEventWithEffects(&current, item, patch.operationID, fingerprint, tagSuppressions)
	if err != nil {
		return pendingPatchTransaction{}, err
	}
	if err := applyManualPatchMetadata(&event, patch.fields, item); err != nil {
		return pendingPatchTransaction{}, err
	}
	eventID, err := newEventID()
	if err != nil {
		return pendingPatchTransaction{}, fmt.Errorf("generate patch event id: %w", err)
	}
	event.ID = eventID
	if err := store.validatePendingEventSize(event); err != nil {
		return pendingPatchTransaction{}, fmt.Errorf("%w: %w", errInvalidItemPatch, err)
	}
	intent := pendingPatchTransaction{
		OperationID:      patch.operationID,
		Fingerprint:      fingerprint,
		ItemID:           patch.itemID,
		Patch:            patch.fields,
		Event:            event,
		MediaTypeChanged: patch.fields.Type != nil && *patch.fields.Type != current.Type,
	}
	if patch.fields.Progress != nil {
		baseline := patchProgressState(&current)
		intent.ProgressBaseline = &baseline
	}
	return intent, nil
}
