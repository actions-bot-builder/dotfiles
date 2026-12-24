package watchlist

import (
	"context"
	"encoding/json/jsontext"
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

func requireQuarantinedSnapshot(t *testing.T, root string, corrupt []byte) {
	t.Helper()
	require.NoFileExists(t, filepath.Join(root, core.SnapshotFilename))
	entries, err := os.ReadDir(filepath.Join(root, storage.SnapshotRecoveryDirName))
	require.NoError(t, err)
	require.Len(t, entries, 1)
	preserved, err := os.ReadFile(filepath.Join(root, storage.SnapshotRecoveryDirName, entries[0].Name()))
	require.NoError(t, err)
	require.Equal(t, corrupt, preserved, "corrupt snapshot bytes must be preserved verbatim")
}

// A malformed local journal line must survive snapshot application.
func TestSnapshotApplicationSurvivesCorruptLocalJournal(t *testing.T) {
	root := t.TempDir()
	require.NoError(t, storage.WriteSnapshot(root, core.Snapshot{
		SchemaVersion:    storage.SnapshotSchemaVersion,
		Timestamp:        regressionTimestamp.Format(time.RFC3339Nano),
		Lamport:          5,
		CompactedOffsets: map[string]uint64{"node-a": 3},
		Items:            []core.MediaItem{{ID: "tt1234567", Title: "Survivor"}},
	}))
	writeRawJournal(t, root, "node-a", "not-json\n")

	state := loadState(t, mustStore(t, root, "node-a"))
	require.Equal(t, "Survivor", state.Items["tt1234567"].Title)
	preserved, err := os.ReadFile(filepath.Join(root, "events", "node-a.jsonl"))
	require.NoError(t, err)
	require.Equal(t, "not-json\n", string(preserved), "corrupt journal line must be preserved for recovery")
}

func copyFileForTest(t *testing.T, source, destination string) {
	t.Helper()
	data, err := os.ReadFile(source)
	require.NoError(t, err)
	require.NoError(t, os.MkdirAll(filepath.Dir(destination), 0o755))
	require.NoError(t, os.WriteFile(destination, data, 0o644))
}

// The discarded snapshot's events must still replay from retained journals.
func TestDivergentSnapshotsConvergeThroughRetainedJournals(t *testing.T) {
	rootA := t.TempDir()
	storeA := mustStore(t, rootA, "node-a")
	_, err := storeA.Append(context.Background(), core.Event{
		Type: core.EventItemUpsert, ItemID: "tt1111111",
		Payload: upsertPayload(t, core.MediaItem{ID: "tt1111111", Title: "From A", AddedAt: regressionTimestamp}),
	})
	require.NoError(t, err)
	compacted, err := storeA.Compact(context.Background(), true, 1)
	require.NoError(t, err)
	require.True(t, compacted)

	rootB := t.TempDir()
	storeB := mustStore(t, rootB, "node-b")
	_, err = storeB.Append(context.Background(), core.Event{
		Type: core.EventItemUpsert, ItemID: "tt2222222",
		Payload: upsertPayload(t, core.MediaItem{ID: "tt2222222", Title: "From B", AddedAt: regressionTimestamp}),
	})
	require.NoError(t, err)
	compacted, err = storeB.Compact(context.Background(), true, 1)
	require.NoError(t, err)
	require.True(t, compacted)

	merged := t.TempDir()
	copyFileForTest(t, filepath.Join(rootA, "events", "node-a.jsonl"), filepath.Join(merged, "events", "node-a.jsonl"))
	copyFileForTest(t, filepath.Join(rootB, "events", "node-b.jsonl"), filepath.Join(merged, "events", "node-b.jsonl"))
	copyFileForTest(t, filepath.Join(rootB, core.SnapshotFilename), filepath.Join(merged, core.SnapshotFilename))

	state := loadState(t, mustStore(t, merged, "node-a"))
	require.Equal(t, "From A", state.Items["tt1111111"].Title)
	require.Equal(t, "From B", state.Items["tt2222222"].Title)

	data, err := os.ReadFile(filepath.Join(merged, "events", "node-a.jsonl"))
	require.NoError(t, err)
	require.Contains(t, string(data), "tt1111111", "the discarded snapshot's events must survive")
}

// Both nodes must derive the same state and revision from merged journals.
func TestTwoNodeJournalUnionConvergesToSameStateAndRevision(t *testing.T) {
	ctx := context.Background()
	rootA := t.TempDir()
	storeA := mustStore(t, rootA, "node-a")
	_, err := storeA.Append(ctx, core.Event{
		Type: core.EventItemUpsert, ItemID: "tt1234567",
		Payload: upsertPayload(t, core.MediaItem{ID: "tt1234567", Title: "Shared", AddedAt: regressionTimestamp}),
	})
	require.NoError(t, err)
	_, err = storeA.Append(ctx, core.Event{
		Type: core.EventItemProgressSet, ItemID: "tt1234567",
		Payload: core.EventPayloadData{core.EventProgressKey: jsontext.Value("2")},
	})
	require.NoError(t, err)

	rootB := t.TempDir()
	storeB := mustStore(t, rootB, "node-b")
	_, err = storeB.Append(ctx, core.Event{
		Type: core.EventItemUpsert, ItemID: "tt7654321",
		Payload: upsertPayload(t, core.MediaItem{ID: "tt7654321", Title: "Only B", AddedAt: regressionTimestamp}),
	})
	require.NoError(t, err)
	// node-b was offline and edited a show node-a had already created.
	_, err = storeB.Append(ctx, core.Event{
		Type: core.EventItemUpsert, ItemID: "tt1234567", Payload: partialNotePayload("offline note"),
	})
	require.NoError(t, err)
	_, err = storeB.Append(ctx, core.Event{
		Type: core.EventIgnoredAdd, ItemID: "tt9999999", Payload: core.EventPayloadData{},
	})
	require.NoError(t, err)

	merged := t.TempDir()
	copyFileForTest(t, filepath.Join(rootA, "events", "node-a.jsonl"), filepath.Join(merged, "events", "node-a.jsonl"))
	copyFileForTest(t, filepath.Join(rootB, "events", "node-b.jsonl"), filepath.Join(merged, "events", "node-b.jsonl"))

	mergedA := mustStore(t, merged, "node-a")
	stateA, revisionA, err := mergedA.LoadStateAndRevision(ctx)
	require.NoError(t, err)
	_, revisionB, err := mustStore(t, merged, "node-b").LoadStateAndRevision(ctx)
	require.NoError(t, err)

	require.NotEmpty(t, revisionA)
	require.Equal(t, revisionA, revisionB, "both nodes must derive the same revision from the union")

	shared := stateA.Items["tt1234567"]
	require.Equal(t, "Shared", shared.Title)
	require.Equal(t, uint32(2), *shared.Progress)
	require.Equal(t, "offline note", *shared.Notes)
	require.Equal(t, "Only B", stateA.Items["tt7654321"].Title)
	_, ignored := stateA.Ignored["tt9999999"]
	require.True(t, ignored)
	require.Zero(t, mergedA.SkippedEventCount())
}

func TestSnapshotRecoveryFromJournals(t *testing.T) {
	t.Run("corrupt snapshot is quarantined and rebuilt", func(t *testing.T) {
		root := t.TempDir()
		corrupt := []byte("<<<<<<< HEAD\n{\"snapshot_id\": \"broken\"}\n")
		require.NoError(t, os.WriteFile(filepath.Join(root, core.SnapshotFilename), corrupt, 0o644))
		writeJournalEventsForTest(t, root, "node-a", core.Event{
			ID: "survivor", Lamport: 1, Sequence: 1, Timestamp: regressionTimestamp,
			NodeID: "node-a", Type: core.EventIgnoredAdd, ItemID: "tt1234567",
			Payload: core.EventPayloadData{},
		})

		state := loadState(t, mustStore(t, root, "node-a"))
		_, ignored := state.Ignored["tt1234567"]
		require.True(t, ignored, "state must be rebuilt from journals")
		requireQuarantinedSnapshot(t, root, corrupt)
	})

	t.Run("a single valid event survives repeated opens", func(t *testing.T) {
		root := t.TempDir()
		require.NoError(t, os.WriteFile(filepath.Join(root, core.SnapshotFilename), []byte("{broken"), 0o644))
		writeJournalEventsForTest(t, root, "node-a", core.Event{
			ID: "only-event", Lamport: 1, Sequence: 1, Timestamp: regressionTimestamp,
			NodeID: "node-a", Type: core.EventIgnoredAdd, ItemID: "tt1234568",
			Payload: core.EventPayloadData{},
		})

		first, err := mustStore(t, root, "node-a").LoadState(context.Background())
		require.NoError(t, err)
		_, ignored := first.Ignored["tt1234568"]
		require.True(t, ignored)
		second, err := mustStore(t, root, "node-a").LoadState(context.Background())
		require.NoError(t, err)
		_, ignored = second.Ignored["tt1234568"]
		require.True(t, ignored, "a quarantined snapshot with valid journals must keep reopening")
	})

	t.Run("archived journals rebuild state", func(t *testing.T) {
		root := t.TempDir()
		archiveDir := filepath.Join(root, "events", "archive", "node-a")
		require.NoError(t, os.MkdirAll(archiveDir, 0o755))
		encoded := mustJSON(t, core.Event{
			ID: "archived", Lamport: 1, Sequence: 1, Timestamp: regressionTimestamp,
			NodeID: "node-a", Type: core.EventIgnoredAdd, ItemID: "tt1234567",
			Payload: core.EventPayloadData{},
		})
		require.NoError(t, os.WriteFile(filepath.Join(archiveDir, "20261019T120000.000000000.jsonl"),
			append(encoded, '\n'), 0o644))
		require.NoError(t, os.WriteFile(filepath.Join(root, core.SnapshotFilename), []byte("{broken"), 0o644))

		_, ignored := loadState(t, mustStore(t, root, "node-a")).Ignored["tt1234567"]
		require.True(t, ignored, "archived journals must be replayed for a corrupt snapshot")
	})
}

func TestSnapshotRecoveryFailuresAreLoud(t *testing.T) {
	t.Run("corrupt snapshot without journals", func(t *testing.T) {
		root := t.TempDir()
		corrupt := []byte("not a snapshot")
		require.NoError(t, os.WriteFile(filepath.Join(root, core.SnapshotFilename), corrupt, 0o644))

		_, err := mustStore(t, root, "node-a").LoadState(context.Background())
		require.ErrorContains(t, err, "no readable event journal lines")
		requireQuarantinedSnapshot(t, root, corrupt)
	})

	t.Run("unreadable recovery directory fails instead of returning an empty store", func(t *testing.T) {
		root := t.TempDir()
		recoveryPath := filepath.Join(root, storage.SnapshotRecoveryDirName)
		require.NoError(t, os.WriteFile(recoveryPath, []byte("not a directory"), 0o644))

		store := mustStore(t, root, "node-a")
		_, err := store.LoadState(context.Background())
		require.ErrorContains(t, err, "inspect watchlist snapshot recovery directory")
		_, err = store.Append(context.Background(), core.Event{
			Type: core.EventIgnoredAdd, ItemID: "tt1234569", Payload: core.EventPayloadData{},
		})
		require.ErrorContains(t, err, "inspect watchlist snapshot recovery directory")

		require.NoError(t, os.Remove(recoveryPath))
		state, err := store.LoadState(context.Background())
		require.NoError(t, err)
		require.Empty(t, state.Items)
	})

	t.Run("unreadable journals keep failing across restarts", func(t *testing.T) {
		root := t.TempDir()
		writeRawJournal(t, root, "node-b", "{torn\n")
		corrupt := []byte("{broken")
		require.NoError(t, os.WriteFile(filepath.Join(root, core.SnapshotFilename), corrupt, 0o644))

		store := mustStore(t, root, "node-a")
		_, err := store.LoadState(context.Background())
		require.ErrorContains(t, err, "no event journal lines could be read")
		// A restart must not turn the failure into a silent empty watchlist.
		_, err = store.LoadState(context.Background())
		require.ErrorContains(t, err, "no event journal lines could be read")

		requireQuarantinedSnapshot(t, root, corrupt)
		journal, err := os.ReadFile(filepath.Join(root, "events", "node-b.jsonl"))
		require.NoError(t, err)
		require.Equal(t, "{torn\n", string(journal), "unreadable journal bytes must never be rewritten")
	})
}

func TestSnapshotRecoveryEdgeCases(t *testing.T) {
	t.Run("empty journals cannot recover a quarantined snapshot", func(t *testing.T) {
		root := t.TempDir()
		writeRawJournal(t, root, "node-b", "")
		require.NoError(t, os.WriteFile(filepath.Join(root, core.SnapshotFilename), []byte("{broken"), 0o644))

		_, err := mustStore(t, root, "node-a").LoadState(context.Background())
		require.ErrorContains(t, err, "no readable event journal lines")
		_, err = mustStore(t, root, "node-a").LoadState(context.Background())
		require.ErrorContains(t, err, "recovery is unresolved")
	})

	t.Run("unresolved recovery refuses append until journals arrive then repairs", func(t *testing.T) {
		root := t.TempDir()
		corrupt := []byte("{broken")
		require.NoError(t, os.WriteFile(filepath.Join(root, core.SnapshotFilename), corrupt, 0o644))
		store := mustStore(t, root, "node-a")
		_, err := store.LoadState(context.Background())
		require.ErrorContains(t, err, "no readable event journal lines")
		_, err = store.LoadState(context.Background())
		require.ErrorContains(t, err, "recovery is unresolved")
		_, err = store.Append(context.Background(), core.Event{
			Type: core.EventIgnoredAdd, ItemID: "tt9000124", Payload: core.EventPayloadData{},
		})
		require.ErrorContains(t, err, "recovery is unresolved")

		// A peer's valid journal establishes recoverable coverage.
		writeJournalEventsForTest(t, root, "node-b", core.Event{
			ID: "peer-event", Lamport: 1, Sequence: 1, Timestamp: regressionTimestamp,
			NodeID: "node-b", Type: core.EventIgnoredAdd, ItemID: "tt9000123", Payload: core.EventPayloadData{},
		})
		restored := mustStore(t, root, "node-a")
		state, err := restored.LoadState(context.Background())
		require.NoError(t, err)
		_, ignored := state.Ignored["tt9000123"]
		require.True(t, ignored)
		requireQuarantinedSnapshot(t, root, corrupt)

		compacted, err := restored.Compact(context.Background(), true, 1)
		require.NoError(t, err)
		require.True(t, compacted)
		require.FileExists(t, filepath.Join(root, core.SnapshotFilename))
		finalState := loadState(t, mustStore(t, root, "node-a"))
		_, ignored = finalState.Ignored["tt9000123"]
		require.True(t, ignored, "the restored snapshot must retain the recovered event")
		entries, err := os.ReadDir(filepath.Join(root, storage.SnapshotRecoveryDirName))
		require.NoError(t, err)
		require.Len(t, entries, 1, "the quarantined bytes must stay available after repair")
		preserved, err := os.ReadFile(filepath.Join(root, storage.SnapshotRecoveryDirName, entries[0].Name()))
		require.NoError(t, err)
		require.Equal(t, corrupt, preserved)
	})

	t.Run("unknown schema is never quarantined", func(t *testing.T) {
		root := t.TempDir()
		future := []byte(`{"schema_version":3,"snapshot_id":"future","compacted_offsets":{}}`)
		require.NoError(t, os.WriteFile(filepath.Join(root, core.SnapshotFilename), future, 0o644))

		_, err := mustStore(t, root, "node-a").LoadState(context.Background())
		require.ErrorContains(t, err, "unsupported watchlist snapshot schema version 3")
		require.FileExists(t, filepath.Join(root, core.SnapshotFilename))
		require.NoDirExists(t, filepath.Join(root, storage.SnapshotRecoveryDirName))
	})
}

// Refused events must stop their own node's offset without blocking others.
func TestAdvanceCompactedOffsets(t *testing.T) {
	events := []core.Event{
		{ID: "a1", NodeID: "node-a", Sequence: 1},
		{ID: "b1", NodeID: "node-b", Sequence: 1},
		{ID: "a2", NodeID: "node-a", Sequence: 2},
		{ID: "b2", NodeID: "node-b", Sequence: 2},
	}
	updated := storage.AdvanceCompactedOffsets(map[string]uint64{}, events, map[string]struct{}{"b1": {}})
	require.Equal(t, uint64(2), updated["node-a"], "other nodes must still compact")
	require.Zero(t, updated["node-b"], "offset must stop before a refused event")

	updated = storage.AdvanceCompactedOffsets(map[string]uint64{}, events, map[string]struct{}{})
	require.Equal(t, uint64(2), updated["node-b"])

	updated = storage.AdvanceCompactedOffsets(map[string]uint64{"node-a": 5}, events, nil)
	require.Equal(t, uint64(5), updated["node-a"], "offsets must never move backwards")

	duplicated := []core.Event{
		{ID: "base", NodeID: "node-a", Sequence: 1},
		{ID: "applied", NodeID: "node-a", Sequence: 2},
		{ID: "refused", NodeID: "node-a", Sequence: 2},
		{ID: "later", NodeID: "node-a", Sequence: 3},
	}
	updated = storage.AdvanceCompactedOffsets(map[string]uint64{}, duplicated, map[string]struct{}{"refused": {}})
	require.Equal(t, uint64(1), updated["node-a"],
		"a refused duplicate must keep the offset before every event at that sequence")
}

func requireReplayStable(t *testing.T, events []core.Event, iterations int) {
	t.Helper()
	wantState, wantSkipped := replayEventsAllowingSkips(events)
	wantRevision := core.RevisionForState(wantState)

	replay := func(evs []core.Event) {
		state, skipped := replayEventsAllowingSkips(evs)
		require.Equal(t, wantSkipped, skipped, "replay must refuse the same events in every ordering")
		require.Equal(t, wantRevision, core.RevisionForState(state))
	}

	random := rand.New(rand.NewSource(42))
	for range iterations {
		permutation := random.Perm(len(events))
		shuffled := make([]core.Event, 0, len(events))
		for _, index := range permutation {
			shuffled = append(shuffled, events[index])
		}
		replay(shuffled)
	}
	replay(append(append([]core.Event(nil), events...), events...))
}

func TestReplayConvergesAcrossPermutationsAndDuplicateEvents(t *testing.T) {
	events := []core.Event{
		{ID: "upsert", Lamport: 1, Timestamp: regressionTimestamp, NodeID: "node-a",
			Type: core.EventItemUpsert, ItemID: "tt1234567",
			Payload: core.EventPayloadData{
				core.ItemUpsertItemKey:    mustJSON(t, core.MediaItem{ID: "tt1234567", Title: "Example", AddedAt: regressionTimestamp}),
				core.ItemUpsertPartialKey: jsontext.Value("false"),
			}},
		{ID: "notes", Lamport: 2, Timestamp: regressionTimestamp, NodeID: "node-b",
			Type: core.EventItemUpsert, ItemID: "tt1234567", Payload: partialNotePayload("later edit")},
		{ID: "backlog", Lamport: 3, Timestamp: regressionTimestamp, NodeID: "node-a",
			Type: core.EventItemBacklogSet, ItemID: "tt1234567",
			Payload: core.EventPayloadData{core.EventBacklogKey: jsontext.Value("true")}},
		{ID: "delete", Lamport: 4, Timestamp: regressionTimestamp, NodeID: "node-b",
			Type: core.EventItemDeleted, ItemID: "tt1234567"},
		{ID: "watch", Lamport: 5, Timestamp: regressionTimestamp, NodeID: "node-a",
			Type: core.EventItemProgressSet, ItemID: "tt1234567",
			Payload: core.EventPayloadData{core.EventProgressKey: jsontext.Value("2")}},
		{ID: "restore", Lamport: 6, Timestamp: regressionTimestamp, NodeID: "node-b",
			Type: core.EventItemRestored, ItemID: "tt1234567"},
		{ID: "unwatch", Lamport: 7, Timestamp: regressionTimestamp, NodeID: "node-a",
			Type: core.EventItemProgressSet, ItemID: "tt1234567"},
		{ID: "delete-again", Lamport: 8, Timestamp: regressionTimestamp, NodeID: "node-b",
			Type: core.EventItemDeleted, ItemID: "tt1234567"},
		{ID: "ignore", Lamport: 9, Timestamp: regressionTimestamp, NodeID: "node-a",
			Type: core.EventIgnoredAdd, ItemID: "tt7654321", Payload: core.EventPayloadData{}},
		{ID: "order", Lamport: 10, Timestamp: regressionTimestamp, NodeID: "node-b",
			Type: core.EventCustomOrderSet, Payload: core.EventPayloadData{core.EventOrderKey: jsontext.Value(`["tt1234567"]`)}},
	}
	requireReplayStable(t, events, 200)
}

// Mixed multi-node event sets must replay identically regardless of arrival order.
func TestReplayRandomizedEventSetsAreOrderIndependentAndIdempotent(t *testing.T) {
	random := rand.New(rand.NewSource(20261019))
	showPayload := func(id, title string, partial bool) core.EventPayloadData {
		if partial {
			return partialNotePayload(title)
		}
		return core.EventPayloadData{
			core.ItemUpsertItemKey:    mustJSON(t, core.MediaItem{ID: id, Title: title, AddedAt: regressionTimestamp}),
			core.ItemUpsertPartialKey: jsontext.Value("false"),
		}
	}

	for scenario := range 60 {
		events := make([]core.Event, 0, 24)
		for index := range 24 {
			id := fmt.Sprintf("tt%07d", 1000000+random.Intn(5))
			event := core.Event{
				ID:        fmt.Sprintf("s%d-e%d", scenario, index),
				Lamport:   uint64(random.Intn(6) + 1), // deliberately creates cross-node ties
				Sequence:  uint64(index + 1),
				Timestamp: regressionTimestamp.Add(time.Duration(index) * time.Second),
				NodeID:    fmt.Sprintf("node-%c", 'a'+random.Intn(3)),
				ItemID:    id,
				Payload:   core.EventPayloadData{},
			}
			switch random.Intn(11) {
			case 0:
				event.Type, event.Payload = core.EventItemUpsert, showPayload(id, fmt.Sprintf("MediaItem %d", index), false)
			case 1:
				event.Type, event.Payload = core.EventItemUpsert, showPayload(id, fmt.Sprintf("Note %d", index), true)
			case 2:
				event.Type = core.EventItemProgressSet
				event.Payload = core.EventPayloadData{core.EventProgressKey: jsontext.Value("2")}
			case 3:
				event.Type = core.EventItemProgressSet
			case 4:
				event.Type = core.EventItemBacklogSet
				event.Payload = core.EventPayloadData{core.EventBacklogKey: jsontext.Value("true")}
			case 5:
				event.Type = core.EventItemDeleted
			case 6:
				event.Type = core.EventItemRestored
			case 7:
				event.Type = core.EventItemPurged
			case 8:
				event.Type = core.EventIgnoredAdd
			case 9:
				event.Type = core.EventIgnoredRemove
			default:
				event.Type = core.EventCustomOrderSet
				event.ID = ""
				event.Payload = core.EventPayloadData{core.EventOrderKey: jsontext.Value(fmt.Sprintf(`["%s"]`, id))}
			}
			events = append(events, event)
		}
		requireReplayStable(t, events, 5)
	}
}

// Replay must read archives when the snapshot lacks that node's offset.
func TestArchivedJournalIsReplayedWhenWinningSnapshotLacksOffset(t *testing.T) {
	root := t.TempDir()
	author := mustStore(t, root, "node-a")
	_, err := author.Append(context.Background(), core.Event{
		Type: core.EventItemUpsert, ItemID: "tt1111111",
		Payload: upsertPayload(t, core.MediaItem{ID: "tt1111111", Title: "From A", AddedAt: regressionTimestamp}),
	})
	require.NoError(t, err)
	compacted, err := author.Compact(context.Background(), true, 1)
	require.NoError(t, err)
	require.True(t, compacted)

	_, err = core.RenewLease(root, "node-a", 100, regressionTimestamp.Add(-10*time.Hour))
	require.NoError(t, err)
	require.NoError(t, pruneJournalWithTestLeases(root, "node-a", root, false))
	require.NoFileExists(t, filepath.Join(root, "events", "node-a.jsonl"))

	require.NoError(t, storage.WriteSnapshot(root, core.Snapshot{
		SnapshotID:       "node-b-generation",
		SchemaVersion:    storage.SnapshotSchemaVersion,
		Timestamp:        regressionTimestamp.Format(time.RFC3339Nano),
		Lamport:          1,
		CompactedOffsets: map[string]uint64{"node-b": 1},
		Items:            []core.MediaItem{{ID: "tt2222222", Title: "From B", AddedAt: regressionTimestamp}},
	}))

	state := loadState(t, mustStore(t, root, "node-b"))
	require.Equal(t, "From A", state.Items["tt1111111"].Title,
		"archived events must survive a snapshot that lacks their node offset")
	require.Equal(t, "From B", state.Items["tt2222222"].Title)
}
