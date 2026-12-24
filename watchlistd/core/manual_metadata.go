// User-entered metadata overrides, which win over provider values.

package core

import (
	"encoding/json/jsontext"
	"encoding/json/v2"
	"fmt"
	"maps"
	"slices"
)

// MediaItem JSON tags own these persisted keys; deriving them avoids another
// copy of the tags in the journal metadata path.
type MediaItemJSONField string

var (
	MediaItemJSONStructFields = JsonStructFieldsFor(MediaItem{})
	MediaItemIDFieldName      = MediaItemJSONStructFields.Key("ID")
	eventJSONFields           = JsonFieldNames(Event{})
	MediaCreatorField         = MediaItemJSONField(MediaItemJSONStructFields.Key("Creator"))
	MediaNotesField           = MediaItemJSONField(MediaItemJSONStructFields.Key("Notes"))
	MediaStatusField          = MediaItemJSONField(MediaItemJSONStructFields.Key("Status"))
	MediaSynopsisField        = MediaItemJSONField(MediaItemJSONStructFields.Key("Synopsis"))
	MediaCoverURLField        = MediaItemJSONField(MediaItemJSONStructFields.Key("CoverURL"))
	MediaUnitNameField        = MediaItemJSONField(MediaItemJSONStructFields.Key("UnitName"))
	MediaTotalUnitsField      = MediaItemJSONField(MediaItemJSONStructFields.Key("TotalUnits"))
)

// A field's presence denotes a manual edit, including an explicit null.
// Provider refreshes carry no manual fields and cannot replace these values.
type manualMetadata map[MediaItemJSONField]jsontext.Value

func (fields manualMetadata) Apply(item *MediaItem) error {
	for field, value := range fields {
		var err error
		switch field {
		case MediaStatusField:
			err = json.Unmarshal(value, &item.Status)
		case MediaSynopsisField:
			err = json.Unmarshal(value, &item.Synopsis)
		case MediaTotalUnitsField:
			err = json.Unmarshal(value, &item.TotalUnits)
		default:
			return fmt.Errorf("unknown manual metadata field %q", field)
		}
		if err != nil {
			return fmt.Errorf("decode manual metadata %s: %w", field, err)
		}
	}
	return nil
}

// Recover ownership for snapshots written before the field existed. The
// covered journal records are retained or archived by compaction and pruning.
// A snapshot with nothing to recover keeps a nil map: replay leaves it nil too,
// and an invented empty map makes the two states compare unequal.
func RecoverSnapshotManualMetadata(snapshot *Snapshot, events []Event) {
	if snapshot.ManualMetadata != nil {
		return
	}
	recovered := make(map[string]manualMetadata)
	covered := make([]Event, 0, len(events))
	for _, event := range events {
		if event.Sequence <= snapshot.CompactedOffsets[event.NodeID] {
			covered = append(covered, event)
		}
	}
	slices.SortFunc(covered, CompareEvents)
	state := WatchlistState{ManualMetadata: recovered}
	seenOperations := make(map[string]bool)
	for _, event := range covered {
		id := CleanID(event.ItemID)
		if event.Type == EventItemPurged {
			delete(state.ManualMetadata, id)
			continue
		}
		if event.OperationID == "" || seenOperations[event.OperationID] ||
			snapshot.OperationReceipts[event.OperationID] != event.Fingerprint {
			continue
		}
		seenOperations[event.OperationID] = true
		if fields, err := manualMetadataFromEvent(event); err == nil && fields.Apply(&MediaItem{}) == nil {
			state.recordManualMetadata(id, fields)
		}
	}
	if len(recovered) > 0 {
		snapshot.ManualMetadata = recovered
	}
}

func ApplySnapshotManualMetadata(state *WatchlistState, item *MediaItem) {
	// Invalid metadata from a manually edited snapshot must not prevent replay.
	_ = state.ManualMetadata[item.ID].Apply(item)
}

func manualMetadataFromEvent(event Event) (manualMetadata, error) {
	if value, present := event.Payload[ManualMetadataKey]; present {
		var fields manualMetadata
		err := json.Unmarshal(value, &fields)
		return fields, err
	}
	// Older PATCH events identify the user operation and include changed
	// fields in their partial item. Other upserts are provider or create work.
	if event.OperationID == "" || !event.IsPartialItemUpsert() {
		return nil, nil
	}
	var delta map[string]jsontext.Value
	if err := json.Unmarshal(event.Payload[ItemUpsertItemKey], &delta); err != nil {
		return nil, err
	}
	fields := make(manualMetadata)
	for _, field := range []MediaItemJSONField{MediaStatusField, MediaSynopsisField, MediaTotalUnitsField} {
		if value, present := delta[string(field)]; present {
			fields[field] = value
		}
	}
	return fields, nil
}

// A nil map stays nil: a replayed state and a snapshot-loaded state are
// compared field by field, and inventing an empty map on one side makes two
// hosts with different compaction histories disagree about the same journals.
func CloneManualMetadata(source map[string]manualMetadata) map[string]manualMetadata {
	if source == nil {
		return nil
	}
	result := make(map[string]manualMetadata, len(source))
	for id, fields := range source {
		result[id] = make(manualMetadata, len(fields))
		for field, value := range fields {
			result[id][field] = value.Clone()
		}
	}
	return result
}

func (state *WatchlistState) recordManualMetadata(id string, fields manualMetadata) {
	if len(fields) == 0 {
		return
	}
	if state.ManualMetadata == nil {
		state.ManualMetadata = make(map[string]manualMetadata)
	}
	if state.ManualMetadata[id] == nil {
		state.ManualMetadata[id] = make(manualMetadata)
	}
	maps.Copy(state.ManualMetadata[id], fields)
}

func ApplyManualPatchMetadata(event *Event, patch PatchItemPayload, item MediaItem) error {
	fields := make(manualMetadata)
	add := func(key MediaItemJSONField, value any) error {
		encoded, err := json.Marshal(value)
		if err == nil {
			fields[key] = encoded
		}
		return err
	}
	if patch.Status != nil {
		if err := add(MediaStatusField, item.Status); err != nil {
			return err
		}
	}
	if patch.Synopsis != nil {
		if err := add(MediaSynopsisField, item.Synopsis); err != nil {
			return err
		}
	}
	if patch.TotalUnits != nil {
		if err := add(MediaTotalUnitsField, item.TotalUnits); err != nil {
			return err
		}
	}
	if len(fields) > 0 {
		encoded, err := json.Marshal(fields)
		if err != nil {
			return err
		}
		event.Payload[ManualMetadataKey] = encoded
	}
	return nil
}
