package watchlist

import (
	"context"
	"encoding/json/jsontext"
	"encoding/json/v2"
	"os"
	"path/filepath"
	"testing"
	"time"

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	storage "github.com/actions-bot-builder/dotfiles/watchlistd/storage"
	"github.com/stretchr/testify/require"
)

func writeRawSnapshotFile(t *testing.T, root, body string) {
	t.Helper()
	require.NoError(t, os.WriteFile(filepath.Join(root, core.SnapshotFilename), []byte(body), 0o644))
}

func futureFieldJournalEvent(t *testing.T, item map[string]any) core.Event {
	t.Helper()
	encoded, err := json.Marshal(item)
	require.NoError(t, err)
	return core.Event{
		ID: "future-event", Lamport: 2, Sequence: 2,
		Timestamp: time.Date(2026, 11, 26, 10, 0, 0, 0, time.UTC),
		NodeID:    "node-a", Type: core.EventItemUpsert, ItemID: "tt7000002",
		Payload: core.EventPayloadData{
			core.ItemUpsertItemKey: encoded, core.ItemUpsertPartialKey: jsontext.Value("false"),
		},
	}
}

func TestNewerSnapshotSchemaIsNotQuarantined(t *testing.T) {
	root := t.TempDir()
	writeRawSnapshotFile(t, root,
		`{"schema_version":3,"items":[{"shaped":"for a newer build"}]}`)

	_, err := storage.ReadSnapshot(root)
	require.Error(t, err)
	require.Contains(t, err.Error(), "unsupported watchlist snapshot schema version 3")
	require.NoDirExists(t, filepath.Join(root, storage.SnapshotRecoveryDirName),
		"a newer schema is not corruption and must not be quarantined")
}

func TestSnapshotRequiresCoverageFieldsBeforeLoadingOffsets(t *testing.T) {
	root := t.TempDir()
	writeRawSnapshotFile(t, root, `{
	  "snapshot_id":"snap-1","schema_version":2,
	  "timestamp":"2026-11-26T10:00:00Z","lamport":1,
	  "items":[],"trash":[],"ignored":[],"custom_order":[]
	}`)
	_, err := storage.ReadSnapshot(root)
	require.ErrorContains(t, err, `required member "compacted_offsets" is missing`)
}

func TestSnapshotRejectsDuplicateNormalizedItemIdentity(t *testing.T) {
	root := t.TempDir()
	writeRawSnapshotFile(t, root, `{
	  "snapshot_id":"snap-1","schema_version":2,
	  "timestamp":"2026-11-26T10:00:00Z","lamport":1,
	  "compacted_offsets":{"node-a":1},
	  "items":[{"id":"tt7000011","type":"tv","title":"One"}],
	  "trash":[{"id":"TT7000011","type":"tv","title":"Duplicate"}],
	  "ignored":[],"custom_order":[]
	}`)
	_, err := storage.ReadSnapshot(root)
	require.ErrorContains(t, err, `item id "tt7000011" appears in both`)
}

func TestSnapshotWriterEmitsRequiredEmptyCollections(t *testing.T) {
	root := t.TempDir()
	require.NoError(t, storage.WriteSnapshot(root, core.Snapshot{SchemaVersion: storage.SnapshotSchemaVersion}))
	snapshot, err := storage.ReadSnapshot(root)
	require.NoError(t, err)
	require.NotEmpty(t, snapshot.SnapshotID)
	require.NotEmpty(t, snapshot.Timestamp)
	require.NotNil(t, snapshot.CompactedOffsets)
	require.NotNil(t, snapshot.Items)
	require.NotNil(t, snapshot.Trash)
	require.NotNil(t, snapshot.Ignored)
	require.NotNil(t, snapshot.CustomOrder)
}

func TestCompactionRefusesUnknownSnapshotItemFields(t *testing.T) {
	root := t.TempDir()
	writeRawSnapshotFile(t, root, `{
	  "snapshot_id":"snap-1","schema_version":2,
	  "timestamp":"2026-11-26T10:00:00Z","lamport":1,
	  "compacted_offsets":{"node-a":1},
	  "items":[{"id":"tt7000001","type":"tv","title":"Known",
	            "added_at":"2026-11-26T09:00:00Z",
	            "future_field":{"keep":true}}],
	  "trash":[],"ignored":[],"custom_order":[]}`)
	writeJournalEventsForTest(t, root, "node-a", futureFieldJournalEvent(t, map[string]any{
		"id": "tt7000002", "type": "tv", "title": "Second",
	}))

	store := mustStore(t, root, "node-a")
	_, err := store.LoadState(context.Background())
	require.NoError(t, err)

	compacted, err := store.Compact(context.Background(), true, 1)
	require.NoError(t, err)
	require.False(t, compacted, "snapshot-only fields must not be erased by compaction")

	data, err := os.ReadFile(filepath.Join(root, core.SnapshotFilename))
	require.NoError(t, err)
	require.Contains(t, string(data), `"future_field"`)
	snapshot, err := storage.ReadSnapshot(root)
	require.NoError(t, err)
	require.Equal(t, map[string]uint64{"node-a": 1}, snapshot.CompactedOffsets,
		"a refused compaction must not advance journal coverage")
}

func TestCompactionRefusesUnknownSnapshotRootFields(t *testing.T) {
	root := t.TempDir()
	writeRawSnapshotFile(t, root, `{
	  "snapshot_id":"snap-1","schema_version":2,
	  "timestamp":"2026-11-26T10:00:00Z","lamport":1,
	  "compacted_offsets":{"node-a":1},
	  "future_root":{"keep":true},
	  "items":[],"trash":[],"ignored":[],"custom_order":[]}`)
	writeJournalEventsForTest(t, root, "node-a", futureFieldJournalEvent(t, map[string]any{
		"id": "tt7000002", "type": "tv", "title": "Second",
	}))

	store := mustStore(t, root, "node-a")
	compacted, err := store.Compact(context.Background(), true, 1)
	require.NoError(t, err)
	require.False(t, compacted)
	data, err := os.ReadFile(filepath.Join(root, core.SnapshotFilename))
	require.NoError(t, err)
	require.Contains(t, string(data), `"future_root"`)
}

func TestCompactionRefusesUnknownItemFieldsInTheJournal(t *testing.T) {
	root := t.TempDir()
	writeJournalEventsForTest(t, root, "node-a", futureFieldJournalEvent(t, map[string]any{
		"id": "tt7000002", "type": "tv", "title": "Second",
		"future_field": map[string]any{"keep": true},
	}))

	store := mustStore(t, root, "node-a")
	compacted, err := store.Compact(context.Background(), true, 1)
	require.NoError(t, err)
	require.False(t, compacted, "an uncompacted upsert with unknown fields must stay replayable")
	require.NoFileExists(t, filepath.Join(root, core.SnapshotFilename),
		"a refused compaction must not publish a lossy snapshot")
}

func writeCompactionBaseSnapshot(t *testing.T, root string) {
	t.Helper()
	writeRawSnapshotFile(t, root, `{
  "snapshot_id":"snap-1","schema_version":2,
  "timestamp":"2026-11-26T10:00:00Z","lamport":1,
  "compacted_offsets":{"node-a":1},
  "items":[{"id":"tt7000001","type":"tv","title":"Known",
             "added_at":"2026-11-26T09:00:00Z"}],
  "trash":[],"ignored":[],"custom_order":[]}`)
}

func futureProgressEvent() core.Event {
	return core.Event{
		ID: "future-progress", Lamport: 2, Sequence: 2,
		Timestamp: time.Date(2026, 11, 26, 10, 1, 0, 0, time.UTC),
		NodeID:    "node-a", Type: core.EventItemProgressSet, ItemID: "tt7000001",
		Payload: core.EventPayloadData{
			core.EventProgressKey: jsontext.Value("2"), "future_progress": jsontext.Value(`{"keep":true}`),
		},
	}
}

func TestCompactionRefusesUnknownEventPayloadFields(t *testing.T) {
	root := t.TempDir()
	writeCompactionBaseSnapshot(t, root)
	event := futureProgressEvent()
	writeJournalEventsForTest(t, root, "node-a", event)

	store := mustStore(t, root, "node-a")
	compacted, err := store.Compact(context.Background(), true, 1)
	require.NoError(t, err)
	require.False(t, compacted, "unknown event payload data must stay replayable")

	snapshot, err := storage.ReadSnapshot(root)
	require.NoError(t, err)
	require.Equal(t, map[string]uint64{"node-a": 1}, snapshot.CompactedOffsets)
	journal, err := os.ReadFile(filepath.Join(root, storage.EventsDirName, "node-a"+storage.JournalFileExt))
	require.NoError(t, err)
	require.Contains(t, string(journal), `"future_progress"`)
}

func TestCompactionRefusesUnknownEventMembers(t *testing.T) {
	root := t.TempDir()
	writeCompactionBaseSnapshot(t, root)
	event := core.Event{
		ID: "future-member", Lamport: 2, Sequence: 2,
		Timestamp: time.Date(2026, 11, 26, 10, 1, 0, 0, time.UTC),
		NodeID:    "node-a", Type: core.EventItemBacklogSet, ItemID: "tt7000001",
		Payload: core.EventPayloadData{core.EventBacklogKey: jsontext.Value("true")},
	}
	encoded, err := json.Marshal(event)
	require.NoError(t, err)
	var members map[string]jsontext.Value
	require.NoError(t, json.Unmarshal(encoded, &members))
	members["future_event_member"] = jsontext.Value(`{"keep":true}`)
	encoded, err = json.Marshal(members)
	require.NoError(t, err)
	path := filepath.Join(root, storage.EventsDirName, "node-a"+storage.JournalFileExt)
	require.NoError(t, os.MkdirAll(filepath.Dir(path), 0o755))
	require.NoError(t, os.WriteFile(path, append(encoded, '\n'), 0o644))

	store := mustStore(t, root, "node-a")
	compacted, err := store.Compact(context.Background(), true, 1)
	require.NoError(t, err)
	require.False(t, compacted, "unknown event members must stay replayable")

	snapshot, err := storage.ReadSnapshot(root)
	require.NoError(t, err)
	require.Equal(t, map[string]uint64{"node-a": 1}, snapshot.CompactedOffsets)
	journal, err := os.ReadFile(path)
	require.NoError(t, err)
	require.Contains(t, string(journal), `"future_event_member"`)
}
