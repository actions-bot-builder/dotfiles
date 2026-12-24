package watchlist

import (
	"context"
	"encoding/json/jsontext"
	"encoding/json/v2"
	"fmt"
	"math/rand"
	"os"
	"path/filepath"
	"testing"
	"time"

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	storage "github.com/actions-bot-builder/dotfiles/watchlistd/storage"
	"github.com/stretchr/testify/require"
)

func writeJournalEventsForTest(t *testing.T, root, nodeID string, events ...core.Event) {
	t.Helper()
	var journal []byte
	for _, event := range events {
		encoded, err := json.Marshal(event)
		require.NoError(t, err)
		journal = append(journal, encoded...)
		journal = append(journal, '\n')
	}
	path := filepath.Join(root, "events", nodeID+".jsonl")
	require.NoError(t, os.MkdirAll(filepath.Dir(path), 0o755))
	require.NoError(t, os.WriteFile(path, journal, 0o644))
}

// buildOutOfOrderSnapshotFixture builds a snapshot whose later edit must sort
// after node-b's lower-Lamport offline upsert.
func buildOutOfOrderSnapshotFixture(t *testing.T) string {
	t.Helper()
	root := t.TempDir()
	added := time.Date(2026, 10, 19, 12, 0, 0, 0, time.UTC)
	offline := added.Add(time.Minute)
	edited := added.Add(2 * time.Minute)
	compactedAt := added.Add(3 * time.Minute)

	createPayload, err := json.Marshal(core.MediaItem{
		ID: "tt1234567", Title: "A title", AddedAt: added,
	})
	require.NoError(t, err)
	offlinePayload, err := json.Marshal(core.MediaItem{
		ID: "tt1234567", Title: "B title", AddedAt: added,
	})
	require.NoError(t, err)
	require.NoError(t, storage.WriteSnapshot(root, core.Snapshot{
		SchemaVersion:    storage.SnapshotSchemaVersion,
		Timestamp:        compactedAt.Format(time.RFC3339Nano),
		Lamport:          3,
		CompactedOffsets: map[string]uint64{"node-a": 2},
		Items: []core.MediaItem{{
			ID: "tt1234567", Title: "A title", AddedAt: added,
			Notes: ptr("A note"),
		}},
	}))
	writeJournalEventsForTest(t, root, "node-a",
		core.Event{
			ID: "a-create", Lamport: 1, Sequence: 1, Timestamp: added,
			NodeID: "node-a", Type: core.EventItemUpsert, ItemID: "tt1234567",
			Payload: core.EventPayloadData{core.ItemUpsertItemKey: createPayload, core.ItemUpsertPartialKey: jsontext.Value("false")},
		},
		core.Event{
			ID: "a-edit", Lamport: 3, Sequence: 2, Timestamp: edited,
			NodeID: "node-a", Type: core.EventItemUpsert, ItemID: "tt1234567",
			Payload: core.EventPayloadData{core.ItemUpsertItemKey: jsontext.Value(`{"notes":"A note"}`), core.ItemUpsertPartialKey: jsontext.Value("true")},
		},
	)
	writeJournalEventsForTest(t, root, "node-b",
		core.Event{
			ID: "b-offline-create", Lamport: 2, Sequence: 1, Timestamp: offline,
			NodeID: "node-b", Type: core.EventItemUpsert, ItemID: "tt1234567",
			Payload: core.EventPayloadData{core.ItemUpsertItemKey: offlinePayload, core.ItemUpsertPartialKey: jsontext.Value("false")},
		},
	)
	return root
}

// buildAmbiguousCoverageWithSkippedJournalFixture forces a rebuild while another
// node's journal is already skippable through the index.
func buildAmbiguousCoverageWithSkippedJournalFixture(t *testing.T) string {
	t.Helper()
	root := t.TempDir()
	timestamp := time.Date(2026, 10, 19, 12, 0, 0, 0, time.UTC)

	showA, err := json.Marshal(core.MediaItem{ID: "tt3000001", Title: "From A", AddedAt: timestamp})
	require.NoError(t, err)
	showB, err := json.Marshal(core.MediaItem{ID: "tt3000002", Title: "From B", AddedAt: timestamp})
	require.NoError(t, err)
	require.NoError(t, storage.WriteSnapshot(root, core.Snapshot{
		SchemaVersion:    storage.SnapshotSchemaVersion,
		Timestamp:        timestamp.Format(time.RFC3339Nano),
		Lamport:          2,
		CompactedOffsets: map[string]uint64{"node-a": 1, "node-b": 1},
		Items: []core.MediaItem{
			{ID: "tt3000001", Title: "From A", AddedAt: timestamp},
			{ID: "tt3000002", Title: "From B", AddedAt: timestamp},
		},
	}))
	writeJournalEventsForTest(t, root, "node-a",
		core.Event{
			ID: "a-base", Lamport: 1, Sequence: 1, Timestamp: timestamp,
			NodeID: "node-a", Type: core.EventItemUpsert, ItemID: "tt3000001",
			Payload: core.EventPayloadData{core.ItemUpsertItemKey: showA, core.ItemUpsertPartialKey: jsontext.Value("false")},
		},
	)
	writeJournalEventsForTest(t, root, "node-b",
		core.Event{
			ID: "b-base", Lamport: 2, Sequence: 1, Timestamp: timestamp,
			NodeID: "node-b", Type: core.EventItemUpsert, ItemID: "tt3000002",
			Payload: core.EventPayloadData{core.ItemUpsertItemKey: showB, core.ItemUpsertPartialKey: jsontext.Value("false")},
		},
		core.Event{
			ID: "b-refused", Lamport: 3, Sequence: 1, Timestamp: timestamp.Add(time.Minute),
			NodeID: "node-b", Type: core.EventItemUpsert, ItemID: "tt3000003",
			Payload: core.EventPayloadData{core.ItemUpsertItemKey: jsontext.Value(`{"notes":"orphan"}`), core.ItemUpsertPartialKey: jsontext.Value("true")},
		},
	)
	return root
}

// A rebuild must reload journals that were skipped through the index.
func TestAmbiguousCoverageRebuildKeepsSkippedCoveredJournals(t *testing.T) {
	root := buildAmbiguousCoverageWithSkippedJournalFixture(t)
	ctx := context.Background()

	store, err := storage.NewJSONLStore(root, "node-c")
	require.NoError(t, err)
	// Prime the journal indexes so the snapshot-backed load can skip node-a.
	_, err = store.Load(ctx)
	require.NoError(t, err)

	state, err := store.LoadState(ctx)
	require.NoError(t, err)
	require.Contains(t, state.Items, "tt3000001", "covered journals skipped during the rebuild must be replayed")
	require.Contains(t, state.Items, "tt3000002")
	require.Equal(t, "From A", state.Items["tt3000001"].Title)
	require.Equal(t, "From B", state.Items["tt3000002"].Title)

	events, err := store.Load(ctx)
	require.NoError(t, err)
	replayState, skipped := replayEventsAllowingSkips(events)
	require.Equal(t, uint64(1), skipped, "the orphan partial upsert remains refused")
	require.Equal(t, replayState, state, "rebuilt state must match a full journal replay")
}

// Snapshot loading must equal a full journal replay.
func TestSnapshotLoadMatchesFullJournalReplayForOfflineEvent(t *testing.T) {
	root := buildOutOfOrderSnapshotFixture(t)
	ctx := context.Background()

	store, err := storage.NewJSONLStore(root, "node-a")
	require.NoError(t, err)
	snapshotState, err := store.LoadState(ctx)
	require.NoError(t, err)

	events, err := store.Load(ctx)
	require.NoError(t, err)
	replayState, err := core.ReplayEvents(events)
	require.NoError(t, err)

	require.Equal(t, replayState, snapshotState,
		"snapshot state must match a full journal replay; otherwise PCs with different compaction histories disagree about the watchlist")
	require.NotNil(t, snapshotState.Items["tt1234567"].Notes)
	require.Equal(t, "A note", *snapshotState.Items["tt1234567"].Notes)
}

// Any snapshot prefix plus the remaining journals must equal a full replay,
// including offline nodes with lower Lamport clocks.
func TestRandomizedSnapshotReplayConvergence(t *testing.T) {
	ctx := context.Background()
	random := rand.New(rand.NewSource(20261020))
	base := time.Date(2026, 10, 19, 12, 0, 0, 0, time.UTC)
	showIDs := []string{"tt5000001", "tt5000002", "tt5000003", "tt5000004"}
	nodes := []struct {
		id      string
		lamport uint64
		events  []core.Event
	}{
		{id: "node-a", lamport: 900},
		{id: "node-b", lamport: 100},
		{id: "node-c", lamport: 500},
	}

	for index := range nodes {
		node := &nodes[index]
		for sequence := 1; sequence <= 80; sequence++ {
			node.lamport += uint64(1 + random.Intn(3))
			at := base.Add(time.Duration(random.Intn(600)) * time.Second)
			id := showIDs[random.Intn(len(showIDs))]
			event := core.Event{
				ID:        fmt.Sprintf("%s-%03d", node.id, sequence),
				Lamport:   node.lamport,
				Sequence:  uint64(sequence),
				Timestamp: at,
				NodeID:    node.id,
				ItemID:    id,
				Payload:   core.EventPayloadData{},
			}
			switch roll := random.Intn(100); {
			case roll < 25:
				event.Type = core.EventItemUpsert
				show := core.MediaItem{ID: id, Title: fmt.Sprintf("%s title %d", node.id, sequence), AddedAt: base}
				if random.Intn(2) == 0 {
					notes := fmt.Sprintf("%s note %d", node.id, sequence)
					show.Notes = &notes
				}
				event.Payload[core.ItemUpsertItemKey] = mustJSON(t, show)
				event.Payload[core.ItemUpsertPartialKey] = jsontext.Value("false")
			case roll < 60:
				event.Type = core.EventItemUpsert
				notes := fmt.Sprintf("%s delta %d", node.id, sequence)
				event.Payload[core.ItemUpsertItemKey] = mustJSON(t, map[string]string{"notes": notes})
				event.Payload[core.ItemUpsertPartialKey] = jsontext.Value("true")
			case roll < 70:
				event.Type = core.EventItemProgressSet
				event.Payload[core.EventProgressKey] = mustJSON(t, 1+random.Intn(3))
			case roll < 75:
				event.Type = core.EventItemProgressSet
			case roll < 80:
				event.Type = core.EventItemBacklogSet
				event.Payload[core.EventBacklogKey] = mustJSON(t, random.Intn(2) == 0)
			case roll < 86:
				event.Type = core.EventItemDeleted
			case roll < 90:
				event.Type = core.EventItemRestored
			case roll < 93:
				event.Type = core.EventItemPurged
			case roll < 97:
				event.Type = core.EventIgnoredAdd
			case roll < 99:
				event.Type = core.EventIgnoredRemove
			default:
				event.Type = core.EventCustomOrderSet
				order := []string{showIDs[random.Intn(len(showIDs))]}
				event.Payload[core.EventOrderKey] = mustJSON(t, order)
			}
			node.events = append(node.events, event)
		}
	}

	var allEvents []core.Event
	for _, node := range nodes {
		allEvents = append(allEvents, node.events...)
	}
	fullReplay, _ := replayEventsAllowingSkips(allEvents)

	for iteration := 0; iteration < 60; iteration++ {
		root := t.TempDir()
		offsets := make(map[string]uint64, len(nodes))
		var covered []core.Event
		for _, node := range nodes {
			offset := uint64(random.Intn(len(node.events) + 1))
			offsets[node.id] = offset
			for _, event := range node.events {
				if event.Sequence <= offset {
					covered = append(covered, event)
				}
			}
			writeJournalEventsForTest(t, root, node.id, node.events...)
		}
		snapshotState, _ := replayEventsAllowingSkips(covered)
		snapshot := storage.SnapshotFromState(snapshotState)
		snapshot.CompactedOffsets = offsets
		snapshot.Timestamp = base.Add(24 * time.Hour).Format(time.RFC3339Nano)
		for _, event := range covered {
			if event.Lamport > snapshot.Lamport {
				snapshot.Lamport = event.Lamport
			}
		}
		require.NoError(t, storage.WriteSnapshot(root, snapshot))

		store, err := storage.NewJSONLStore(root, "node-a")
		require.NoError(t, err)
		state, err := store.LoadState(ctx)
		require.NoError(t, err)
		require.Equal(t, fullReplay, state,
			"iteration %d offsets %v: snapshot load diverged from full replay", iteration, offsets)
	}
}

// A snapshot written before manual_metadata existed must load exactly like a
// full replay, including when its covered journals hold no manual edit. Recovery
// used to invent an empty map there, so the same journals produced a different
// state depending on each host's compaction history.
func TestSnapshotWithoutManualMetadataMatchesFullReplay(t *testing.T) {
	root := t.TempDir()
	at := time.Date(2026, 11, 2, 9, 0, 0, 0, time.UTC)
	item := core.MediaItem{ID: "tt6000001", Title: "No manual edits", AddedAt: at}
	payload, err := json.Marshal(item)
	require.NoError(t, err)
	events := []core.Event{{
		ID: "a-1", Lamport: 1, Sequence: 1, Timestamp: at, NodeID: "node-a",
		Type: core.EventItemUpsert, ItemID: item.ID, OperationID: "op-1", Fingerprint: "fp-1",
		Payload: core.EventPayloadData{core.ItemUpsertItemKey: payload, core.ItemUpsertPartialKey: jsontext.Value("false")},
	}}
	replayState, err := core.ReplayEvents(events)
	require.NoError(t, err)
	require.Nil(t, replayState.ManualMetadata)
	require.NotEmpty(t, replayState.OperationReceipts)

	snapshot := storage.SnapshotFromState(replayState)
	// The shape an older build wrote: receipts, no manual_metadata member.
	snapshot.ManualMetadata = nil
	snapshot.CompactedOffsets = map[string]uint64{"node-a": 1}
	require.NoError(t, storage.WriteSnapshot(root, snapshot))
	writeJournalEventsForTest(t, root, "node-a", events...)

	store, err := storage.NewJSONLStore(root, "node-a")
	require.NoError(t, err)
	state, err := store.LoadState(context.Background())
	require.NoError(t, err)
	require.Nil(t, state.ManualMetadata, "recovery with nothing to recover must not invent an empty map")
	require.Equal(t, replayState, state)
}

// Compaction must not persist a journal-only rebuild that drops snapshot data.
func TestCompactionRefusesToDropSnapshotOnlyEvents(t *testing.T) {
	root := t.TempDir()
	timestamp := time.Date(2026, 10, 19, 12, 0, 0, 0, time.UTC)
	require.NoError(t, storage.WriteSnapshot(root, core.Snapshot{
		SchemaVersion:    storage.SnapshotSchemaVersion,
		Timestamp:        timestamp.Format(time.RFC3339Nano),
		Lamport:          1,
		CompactedOffsets: map[string]uint64{"node-b": 1},
		Items:            []core.MediaItem{{ID: "tt4000002", Title: "From B", AddedAt: timestamp}},
	}))
	showA, err := json.Marshal(core.MediaItem{ID: "tt4000001", Title: "From A", AddedAt: timestamp})
	require.NoError(t, err)
	writeJournalEventsForTest(t, root, "node-a",
		core.Event{
			ID: "a-base", Lamport: 1, Sequence: 1, Timestamp: timestamp,
			NodeID: "node-a", Type: core.EventItemUpsert, ItemID: "tt4000001",
			Payload: core.EventPayloadData{core.ItemUpsertItemKey: showA, core.ItemUpsertPartialKey: jsontext.Value("false")},
		},
	)

	store, err := storage.NewJSONLStore(root, "node-a")
	require.NoError(t, err)
	state, err := store.LoadState(context.Background())
	require.NoError(t, err)
	require.Contains(t, state.Items, "tt4000002", "snapshot-only state must be kept while its journal is missing")

	compacted, err := store.Compact(context.Background(), true, 1)
	require.NoError(t, err)
	require.False(t, compacted, "compaction must refuse to write a snapshot that drops snapshot-only events")

	snapshot, err := storage.ReadSnapshot(root)
	require.NoError(t, err)
	require.Equal(t, map[string]uint64{"node-b": 1}, snapshot.CompactedOffsets)
	require.Len(t, snapshot.Items, 1)
	require.Equal(t, "From B", snapshot.Items[0].Title)
	require.Contains(t, state.Items, "tt4000001")
}

// Compaction must not freeze an incorrectly ordered replay into the snapshot.
func TestCompactionAfterOutOfOrderReplayDoesNotFreezeStaleState(t *testing.T) {
	root := buildOutOfOrderSnapshotFixture(t)
	ctx := context.Background()

	store, err := storage.NewJSONLStore(root, "node-a")
	require.NoError(t, err)
	compacted, err := store.Compact(ctx, true, 1)
	require.NoError(t, err)
	require.True(t, compacted)

	events, err := store.Load(ctx)
	require.NoError(t, err)
	replayState, err := core.ReplayEvents(events)
	require.NoError(t, err)

	snapshot, err := storage.ReadSnapshot(root)
	require.NoError(t, err)
	require.Equal(t, replayState, storage.StateFromSnapshot(snapshot),
		"compaction must not persist a state that full replay would never produce")

	reloaded, err := storage.NewJSONLStore(root, "node-b")
	require.NoError(t, err)
	state, err := reloaded.LoadState(ctx)
	require.NoError(t, err)
	require.Equal(t, replayState, state)
	require.NotNil(t, state.Items["tt1234567"].Notes)
	require.Equal(t, "A note", *state.Items["tt1234567"].Notes)
}

// A missing journal sequence must stop the offset before the hole: advancing
// past it would hide the event when the journal line comes back.
func TestCompactionRefusesJournalSequenceGaps(t *testing.T) {
	root := t.TempDir()
	ctx := context.Background()
	timestamp := time.Date(2026, 11, 2, 9, 0, 0, 0, time.UTC)

	events := make([]core.Event, 0, 3)
	for sequence := uint64(1); sequence <= 3; sequence++ {
		item, err := json.Marshal(core.MediaItem{
			ID:      fmt.Sprintf("tt500000%d", sequence),
			Title:   fmt.Sprintf("Item %d", sequence),
			AddedAt: timestamp,
		})
		require.NoError(t, err)
		events = append(events, core.Event{
			ID:        fmt.Sprintf("a-%d", sequence),
			Lamport:   sequence,
			Sequence:  sequence,
			Timestamp: timestamp.Add(time.Duration(sequence) * time.Minute),
			NodeID:    "node-a",
			Type:      core.EventItemUpsert,
			ItemID:    fmt.Sprintf("tt500000%d", sequence),
			Payload:   core.EventPayloadData{core.ItemUpsertItemKey: item, core.ItemUpsertPartialKey: jsontext.Value("false")},
		})
	}

	writeJournalEventsForTest(t, root, "node-a", events[0], events[2])
	store, err := storage.NewJSONLStore(root, "node-a")
	require.NoError(t, err)
	compacted, err := store.Compact(ctx, true, 1)
	require.NoError(t, err)
	require.False(t, compacted, "compaction must refuse a journal whose sequence coverage has a gap")
	snapshot, err := storage.ReadSnapshot(root)
	require.NoError(t, err)
	require.Zero(t, snapshot.CompactedOffsets["node-a"],
		"a gapped journal must leave the compacted offset where it was")

	writeJournalEventsForTest(t, root, "node-a", events...)
	compacted, err = store.Compact(ctx, true, 1)
	require.NoError(t, err)
	require.True(t, compacted, "a restored sequence makes the same journals safe to compact")
	snapshot, err = storage.ReadSnapshot(root)
	require.NoError(t, err)
	require.Equal(t, uint64(3), snapshot.CompactedOffsets["node-a"])

	replayState, err := core.ReplayEvents(events)
	require.NoError(t, err)
	require.Equal(t, replayState, storage.StateFromSnapshot(snapshot))
}
