// Snapshot encode/decode and conversion to and from WatchlistState.

package storage

import (
	"context"
	"encoding/json/jsontext"
	"encoding/json/v2"
	"errors"
	"fmt"
	"log/slog"
	"os"
	"path/filepath"
	"slices"
	"strings"
	"time"

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	"github.com/samber/lo"
)

func ReadSnapshot(rootDir string) (core.Snapshot, error) {
	snapshot, _, err := readSnapshotWithIssue(rootDir)
	return snapshot, err
}

func readSnapshotWithIssue(rootDir string) (core.Snapshot, error, error) {
	snapshot := newSnapshot()
	path := filepath.Join(rootDir, core.SnapshotFilename)
	data, err := os.ReadFile(path)
	if errors.Is(err, os.ErrNotExist) {
		quarantined, quarantineErr := hasQuarantinedSnapshot(rootDir)
		if quarantineErr != nil {
			issue := fmt.Errorf("inspect watchlist snapshot recovery directory: %w", quarantineErr)
			return core.Snapshot{}, issue, issue
		}
		if quarantined && !hasEventJournalData(rootDir) {
			issue := errors.New("watchlist snapshot recovery is unresolved: no readable journal events are available")
			return core.Snapshot{}, issue, issue
		}
		return snapshot, nil, nil
	}
	if err != nil {
		return core.Snapshot{}, nil, fmt.Errorf("read watchlist snapshot: %w", err)
	}
	// Read the schema marker before the typed document: a newer snapshot may
	// use shapes this build cannot decode, and that is not corruption.
	var envelope struct {
		SchemaVersion jsontext.Value `json:"schema_version"`
	}
	envelopeErr := json.Unmarshal(data, &envelope)
	if envelopeErr == nil && len(envelope.SchemaVersion) > 0 {
		var version int
		if err := json.Unmarshal(envelope.SchemaVersion, &version); err != nil || version != SnapshotSchemaVersion {
			return core.Snapshot{}, nil, fmt.Errorf("unsupported watchlist snapshot schema version %s", envelope.SchemaVersion)
		}
	}
	if err := json.Unmarshal(data, &snapshot); err != nil {
		recoveryPath, quarantineErr := quarantineCorruptFile(rootDir, SnapshotRecoveryDirName, "snapshot", path, false)
		if quarantineErr != nil {
			issue := fmt.Errorf("preserving corrupt watchlist snapshot %q failed: %w", path, quarantineErr)
			return core.Snapshot{}, issue, fmt.Errorf("decode watchlist snapshot: %w; preserving corrupt snapshot failed: %w", err, quarantineErr)
		}
		issue := fmt.Errorf("corrupt watchlist snapshot quarantined at %s and rebuilt from event journals: %w", recoveryPath, err)
		if !hasEventJournalData(rootDir) {
			return core.Snapshot{}, issue, fmt.Errorf("watchlist snapshot is corrupt and no readable event journal lines are available to rebuild it: %w (preserved at %s)", err, recoveryPath)
		}
		slog.Error("Quarantined corrupt watchlist snapshot; rebuilding state from event journals",
			"path", path, "recovery", recoveryPath, "error", err)
		return newSnapshot(), issue, nil
	}
	if snapshot.SchemaVersion != SnapshotSchemaVersion {
		return core.Snapshot{}, nil, fmt.Errorf("unsupported watchlist snapshot schema version %d", snapshot.SchemaVersion)
	}
	if err := validateSnapshot(data, snapshot); err != nil {
		issue := fmt.Errorf("watchlist snapshot failed validation: %w", err)
		return core.Snapshot{}, issue, fmt.Errorf("validate watchlist snapshot: %w", err)
	}
	if snapshot.CompactedOffsets == nil {
		snapshot.CompactedOffsets = make(map[string]uint64)
	}
	snapshot.UnknownFields = snapshotUnknownField(data)
	return snapshot, nil, nil
}

func (store *JSONLStore) readSnapshot(ctx context.Context) (core.Snapshot, error) {
	snapshot, issue, err := readSnapshotWithIssue(store.RootDir)
	if issue != nil {
		store.reportStorageIssue(ctx, core.JobSnapshotIntegrity, issue)
	}
	return snapshot, err
}

func WriteSnapshot(rootDir string, snapshot core.Snapshot) error {
	if snapshot.SnapshotID == "" {
		id, err := core.NewEventID()
		if err != nil {
			return err
		}
		snapshot.SnapshotID = id
	}
	if snapshot.Timestamp == "" {
		snapshot.Timestamp = time.Now().UTC().Format(time.RFC3339Nano)
	}
	if snapshot.CompactedOffsets == nil {
		snapshot.CompactedOffsets = make(map[string]uint64)
	}
	if snapshot.Items == nil {
		snapshot.Items = []core.MediaItem{}
	}
	if snapshot.Trash == nil {
		snapshot.Trash = []core.MediaItem{}
	}
	if snapshot.Ignored == nil {
		snapshot.Ignored = []string{}
	}
	if snapshot.CustomOrder == nil {
		snapshot.CustomOrder = []string{}
	}
	if err := core.WriteJSONSidecar(filepath.Join(rootDir, core.SnapshotFilename), snapshot, json.Deterministic(true)); err != nil {
		return fmt.Errorf("write watchlist snapshot: %w", err)
	}
	return nil
}

func validateSnapshot(data []byte, snapshot core.Snapshot) error {
	var fields map[string]jsontext.Value
	if err := json.Unmarshal(data, &fields); err != nil {
		return err
	}
	for _, name := range []string{
		"snapshot_id", "schema_version", "timestamp", "lamport", "compacted_offsets",
		"items", "trash", "ignored", "custom_order",
	} {
		raw := fields[name]
		if len(raw) == 0 {
			return fmt.Errorf("required member %q is missing", name)
		}
	}
	if strings.TrimSpace(snapshot.SnapshotID) == "" {
		return errors.New("snapshot_id must not be empty")
	}
	if _, err := time.Parse(time.RFC3339Nano, snapshot.Timestamp); err != nil {
		return fmt.Errorf("timestamp is invalid: %w", err)
	}
	compactedOffsets := fields["compacted_offsets"]
	if len(compactedOffsets) == 0 || compactedOffsets[0] != '{' || snapshot.CompactedOffsets == nil {
		return errors.New("compacted_offsets must be an object")
	}
	for nodeID := range snapshot.CompactedOffsets {
		if !core.ValidNodeID(nodeID) {
			return fmt.Errorf("compacted_offsets contains invalid node id %q", nodeID)
		}
	}
	for _, name := range []string{"items", "trash", "ignored", "custom_order"} {
		raw := fields[name]
		if len(raw) == 0 || raw[0] != '[' {
			return fmt.Errorf("%s must be an array", name)
		}
	}
	seen := make(map[string]string, len(snapshot.Items)+len(snapshot.Trash))
	for section, items := range map[string][]core.MediaItem{
		"items": snapshot.Items,
		"trash": snapshot.Trash,
	} {
		for _, item := range items {
			id, valid := core.CleanMediaID(item.ID)
			if !valid {
				return fmt.Errorf("%s contains an invalid item id %q", section, item.ID)
			}
			if previous, exists := seen[id]; exists {
				return fmt.Errorf("item id %q appears in both %s and %s", id, previous, section)
			}
			seen[id] = section
		}
	}
	return nil
}

func StateFromSnapshot(snapshot core.Snapshot) core.WatchlistState {
	state := core.WatchlistState{
		Items:             make(map[string]core.MediaItem, len(snapshot.Items)),
		Trash:             make(map[string]core.MediaItem, len(snapshot.Trash)),
		Ignored:           make(map[string]struct{}, len(snapshot.Ignored)),
		CustomOrder:       append([]string(nil), snapshot.CustomOrder...),
		OperationReceipts: lo.Assign(map[string]string{}, snapshot.OperationReceipts),
		ManualMetadata:    core.CloneManualMetadata(snapshot.ManualMetadata),
		TagSuppressions: lo.MapValues(snapshot.TagSuppressions, func(tags []string, _ string) []string {
			return slices.Clone(tags)
		}),
	}
	for _, item := range snapshot.Items {
		item.ID = core.CleanID(item.ID)
		item.IsDeleted = nil
		core.NormalizeMediaItem(&item)
		core.ApplySnapshotManualMetadata(&state, &item)
		state.Items[item.ID] = item
	}
	for _, item := range snapshot.Trash {
		item.ID = core.CleanID(item.ID)
		deleted := true
		item.IsDeleted = &deleted
		core.NormalizeMediaItem(&item)
		core.ApplySnapshotManualMetadata(&state, &item)
		state.Trash[item.ID] = item
	}
	for _, id := range snapshot.Ignored {
		state.Ignored[core.CleanID(id)] = struct{}{}
	}
	return state
}

func SnapshotFromState(state core.WatchlistState) core.Snapshot {
	return core.Snapshot{
		SchemaVersion:     SnapshotSchemaVersion,
		Timestamp:         time.Now().UTC().Format(time.RFC3339Nano),
		CompactedOffsets:  make(map[string]uint64),
		Items:             core.SortedItems(state.Items),
		Trash:             core.SortedItems(state.Trash),
		Ignored:           core.SortedIDs(state.Ignored),
		CustomOrder:       append([]string(nil), state.CustomOrder...),
		OperationReceipts: lo.Assign(map[string]string{}, state.OperationReceipts),
		ManualMetadata:    core.CloneManualMetadata(state.ManualMetadata),
		TagSuppressions: lo.MapValues(state.TagSuppressions, func(tags []string, _ string) []string {
			return slices.Clone(tags)
		}),
	}
}
