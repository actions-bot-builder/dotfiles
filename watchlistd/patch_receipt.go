// Normalizes patches and fingerprints them for replay-safe receipts.

package watchlist

import (
	"context"
	"crypto/sha256"
	"encoding/hex"
	"encoding/json/jsontext"
	"encoding/json/v2"
	"errors"
	"fmt"
	"strings"
)

var errOperationIDReused = errors.New(string(apiErrorOperationIDReused))

type patchReceiptReader interface {
	LoadState(context.Context) (WatchlistState, error)
}

type patchJournalReader interface {
	Load(context.Context) ([]Event, error)
}

func normalizedPatchForOperation(patch PatchItemPayload) PatchItemPayload {
	patch.Title = normalizePresentPointer(patch.Title, strings.TrimSpace)
	patch.Creator = normalizePresentPointer(patch.Creator, strings.TrimSpace)
	patch.Notes = normalizePresentPointer(patch.Notes, strings.TrimSpace)
	patch.Synopsis = normalizePresentPointer(patch.Synopsis, cleanHTMLSummary)
	patch.CoverURL = normalizePresentPointer(patch.CoverURL, strings.TrimSpace)
	patch.UnitName = normalizePresentPointer(patch.UnitName, strings.TrimSpace)
	patch.Status = normalizePresentPointer(patch.Status, strings.TrimSpace)
	patch.Collection = normalizePresentPointer(patch.Collection, strings.TrimSpace)
	patch.LastRead = normalizePresentPointer(patch.LastRead, strings.TrimSpace)
	patch.PosterStatus = normalizePresentPointer(patch.PosterStatus, func(value string) string {
		return cleanID(value)
	})
	patch.Tags = cloneStringSlice(patch.Tags)
	return patch
}

func normalizePresentPointer(value *string, normalize func(string) string) *string {
	if value == nil {
		return nil
	}
	result := normalize(*value)
	return &result
}

func patchFingerprint(itemID string, patch PatchItemPayload) (string, error) {
	return hashPatchOperation(itemID, normalizedPatchForOperation(patch))
}

func hashPatchOperation(itemID string, normalized PatchItemPayload) (string, error) {
	canonical := struct {
		ItemID string           `json:"item_id"`
		Patch  PatchItemPayload `json:"patch"`
	}{ItemID: cleanID(itemID), Patch: normalized}
	data, err := json.Marshal(canonical)
	if err != nil {
		return "", fmt.Errorf("encode normalized patch: %w", err)
	}
	digest := sha256.Sum256(data)
	return hex.EncodeToString(digest[:]), nil
}

// Legacy receipts erased blank field presence when hashing. A journal delta
// with an explicit null proves a clear changed shared state at commit time.
// If the original request left no such evidence, report a conflict and keep
// the existing receipt instead of replaying an ambiguous operation.
func matchesLegacyClearReceipt(store patchJournalReader, prior, operationID, itemID string, patch PatchItemPayload) (bool, error) {
	legacy := normalizedPatchForOperation(patch)
	// The shared journal cannot prove a machine-local field was cleared.
	for _, value := range []*string{legacy.Collection, legacy.LastRead, legacy.PosterStatus} {
		if value != nil && *value == "" {
			return false, nil
		}
	}
	var clears []mediaItemJSONField
	for _, field := range []struct {
		name  mediaItemJSONField
		value **string
	}{
		{mediaCreatorField, &legacy.Creator},
		{mediaNotesField, &legacy.Notes},
		{mediaSynopsisField, &legacy.Synopsis},
		{mediaCoverURLField, &legacy.CoverURL},
		{mediaUnitNameField, &legacy.UnitName},
		{mediaStatusField, &legacy.Status},
	} {
		value := *field.value
		if value == nil || *value != "" {
			continue
		}
		*field.value = nil
		clears = append(clears, field.name)
	}
	if len(clears) == 0 {
		return false, nil
	}
	fingerprint, err := hashPatchOperation(itemID, legacy)
	if err != nil || fingerprint != prior {
		return false, err
	}
	events, err := store.Load(context.Background())
	if err != nil {
		return false, err
	}
	for _, event := range events {
		if event.OperationID != operationID || event.Fingerprint != prior ||
			event.ItemID != itemID || !event.isPartialItemUpsert() {
			continue
		}
		var fields map[string]jsontext.Value
		if err := json.Unmarshal(event.Payload[itemUpsertItemKey], &fields); err != nil {
			return false, err
		}
		for _, field := range clears {
			if !payloadClearsField(fields[string(field)]) {
				return false, nil
			}
		}
		return true, nil
	}
	return false, nil
}

func eventOperationReceipt(store patchReceiptReader, operationID string) (string, bool, error) {
	state, err := store.LoadState(context.Background())
	if err != nil {
		return "", false, err
	}
	fingerprint, found := state.OperationReceipts[operationID]
	return fingerprint, found, nil
}
