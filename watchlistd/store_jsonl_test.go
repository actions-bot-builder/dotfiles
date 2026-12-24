package watchlist

import (
	"context"
	"encoding/json/jsontext"
	"encoding/json/v2"
	"fmt"
	"os"
	"path/filepath"
	"strings"
	"testing"
	"time"

	"github.com/actions-bot-builder/dotfiles/watchlistd/anilist"
	app "github.com/actions-bot-builder/dotfiles/watchlistd/app"
	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	storage "github.com/actions-bot-builder/dotfiles/watchlistd/storage"
	watchorder "github.com/actions-bot-builder/dotfiles/watchlistd/watchorder"
	"github.com/samber/lo"
	"github.com/stretchr/testify/require"
)

func TestJSONLStoreAppendsDurableNodeIsolatedEvents(t *testing.T) {
	root := t.TempDir()
	nodeA, err := storage.NewJSONLStore(root, "host-a")
	require.NoError(t, err)
	nodeB, err := storage.NewJSONLStore(root, "host-b")
	require.NoError(t, err)

	first, err := nodeA.Append(context.Background(), core.Event{
		Type:      core.EventItemUpsert,
		ItemID:    "tt1234567",
		Timestamp: time.Date(2026, 10, 19, 12, 0, 0, 0, time.UTC),
		Payload: core.EventPayloadData{
			core.ItemUpsertItemKey: jsontext.Value(`{"title":"Example"}`),
		},
	})
	require.NoError(t, err)
	require.NotEmpty(t, first.ID)
	require.Equal(t, uint64(1), first.Lamport)

	second, err := nodeB.Append(context.Background(), core.Event{
		Type:      core.EventIgnoredAdd,
		ItemID:    "tt7654321",
		Timestamp: first.Timestamp,
		Payload:   core.EventPayloadData{},
	})
	require.NoError(t, err)
	require.Equal(t, uint64(2), second.Lamport)

	events, err := nodeA.Load(context.Background())
	require.NoError(t, err)
	require.Len(t, events, 2)
	require.FileExists(t, filepath.Join(root, "events", "host-b.jsonl"))
	require.FileExists(t, filepath.Join(root, "events", "host-a.jsonl"))
	require.Equal(t, "host-a", events[0].NodeID)
	require.Equal(t, "host-b", events[1].NodeID)
}

func TestJSONLStoreAdvancesClockAndRejectsCrossNodeWrites(t *testing.T) {
	root := t.TempDir()
	store, err := storage.NewJSONLStore(root, "node-a")
	require.NoError(t, err)
	baseEvent := core.Event{Type: core.EventIgnoredAdd, ItemID: "tt1234567", Payload: core.EventPayloadData{}}
	first, err := store.Append(context.Background(), baseEvent)
	require.NoError(t, err)
	baseEvent.Lamport = first.Lamport
	second, err := store.Append(context.Background(), baseEvent)
	require.NoError(t, err)
	require.Equal(t, first.Lamport+1, second.Lamport)

	baseEvent.NodeID = "node-b"
	_, err = store.Append(context.Background(), baseEvent)
	require.Error(t, err)
}

func TestJSONLStoreCacheInvalidatesForRemoteJournalChanges(t *testing.T) {
	root := t.TempDir()
	store, err := storage.NewJSONLStore(root, "node-a")
	require.NoError(t, err)
	_, err = store.Append(context.Background(), core.Event{
		Type: core.EventIgnoredAdd, ItemID: "tt3333333", Payload: core.EventPayloadData{},
	})
	require.NoError(t, err)
	initialRevision, err := store.Revision(context.Background())
	require.NoError(t, err)

	remoteEvent := core.Event{
		ID: "remote-event", Lamport: 2, Sequence: 1, Timestamp: time.Now().UTC(),
		NodeID: "node-b", Type: core.EventIgnoredAdd, ItemID: "tt7654321",
		Payload: core.EventPayloadData{},
	}
	encoded, err := json.Marshal(remoteEvent)
	require.NoError(t, err)
	remotePath := filepath.Join(root, "events", "node-b.jsonl")
	require.NoError(t, os.WriteFile(remotePath, append(encoded, '\n'), 0o644))

	state, err := store.LoadState(context.Background())
	require.NoError(t, err)
	_, remoteVisible := state.Ignored["tt7654321"]
	require.False(t, remoteVisible, "cached state should remain stable until invalidated")

	store.InvalidateCache()
	state, err = store.LoadState(context.Background())
	require.NoError(t, err)
	_, remoteVisible = state.Ignored["tt7654321"]
	require.True(t, remoteVisible)
	updatedRevision, err := store.Revision(context.Background())
	require.NoError(t, err)
	require.NotEqual(t, initialRevision, updatedRevision)
}

func TestTwoStoresSameNodeDoNotReuseSequence(t *testing.T) {
	root := t.TempDir()
	first, err := storage.NewJSONLStore(root, "same-node")
	require.NoError(t, err)
	second, err := storage.NewJSONLStore(root, "same-node")
	require.NoError(t, err)

	appendEvent := func(store *storage.JSONLStore, imdbID string) core.Event {
		t.Helper()
		event, appendErr := store.Append(context.Background(), core.Event{
			Type: core.EventIgnoredAdd, ItemID: imdbID, Payload: core.EventPayloadData{},
		})
		require.NoError(t, appendErr)
		return event
	}
	firstEvent := appendEvent(first, "tt1234567")
	appendEvent(second, "tt7654321")
	thirdEvent := appendEvent(first, "tt2345678")
	require.Equal(t, firstEvent.Sequence+2, thirdEvent.Sequence)
}

func TestTwoStoresSameNodeRefreshStateBeforeAssigningLamport(t *testing.T) {
	root := t.TempDir()
	first, err := storage.NewJSONLStore(root, "same-node")
	require.NoError(t, err)
	second, err := storage.NewJSONLStore(root, "same-node")
	require.NoError(t, err)
	appendOrder := func(store *storage.JSONLStore, order string) {
		_, appendErr := store.Append(context.Background(), core.Event{Type: core.EventCustomOrderSet, Payload: core.EventPayloadData{core.EventOrderKey: jsontext.Value(order)}})
		require.NoError(t, appendErr)
	}
	appendOrder(first, `["first"]`)
	appendOrder(second, `["second"]`)
	appendOrder(first, `["final"]`)
	state, err := storage.NewJSONLStore(root, "same-node")
	require.NoError(t, err)
	loaded, err := state.LoadState(context.Background())
	require.NoError(t, err)
	require.Equal(t, []string{"final"}, loaded.CustomOrder)
}

func TestAppendSucceedsWhenLocalStateCannotApplyPartialEvent(t *testing.T) {
	root := t.TempDir()
	store, err := storage.NewJSONLStore(root, "node-a")
	require.NoError(t, err)
	_, err = store.LoadState(context.Background())
	require.NoError(t, err)
	event, err := store.Append(context.Background(), core.Event{
		Type: core.EventItemUpsert, ItemID: "tt1234567",
		Payload: core.EventPayloadData{
			core.ItemUpsertItemKey: jsontext.Value(`{"notes":"offline edit"}`), core.ItemUpsertPartialKey: jsontext.Value("true"),
		},
	})
	require.NoError(t, err)
	require.NotEmpty(t, event.ID)
	state, err := store.LoadState(context.Background())
	require.NoError(t, err)
	require.NotContains(t, state.Items, "tt1234567")
	require.Equal(t, uint64(1), store.SkippedEventCount())
}

func TestStaleLamportEventIsAppliedAndReported(t *testing.T) {
	root := t.TempDir()
	snapshotTime := time.Date(2026, 10, 19, 12, 0, 0, 0, time.UTC)
	require.NoError(t, storage.WriteSnapshot(root, core.Snapshot{
		SchemaVersion: storage.SnapshotSchemaVersion, Timestamp: snapshotTime.Format(time.RFC3339Nano),
		Lamport: 10, CompactedOffsets: map[string]uint64{},
	}))
	event := core.Event{
		ID: "stale", Lamport: 5, Sequence: 1, Timestamp: snapshotTime.Add(-time.Hour),
		NodeID: "node-b", Type: core.EventIgnoredAdd, ItemID: "tt1234567", Payload: core.EventPayloadData{},
	}
	encoded, err := json.Marshal(event)
	require.NoError(t, err)
	journalDir := filepath.Join(root, "events")
	require.NoError(t, os.MkdirAll(journalDir, 0o755))
	require.NoError(t, os.WriteFile(filepath.Join(journalDir, "node-b.jsonl"), append(encoded, '\n'), 0o644))
	store, err := storage.NewJSONLStore(root, "node-a")
	require.NoError(t, err)
	state, err := store.LoadState(context.Background())
	require.NoError(t, err)
	// node-b has no snapshot offset, so the lagging event must still apply.
	require.Contains(t, state.Ignored, "tt1234567")
	require.Equal(t, uint64(1), store.SkippedEventCount())
}

func TestCompactionKeepsSnapshotIdentityForUnchangedState(t *testing.T) {
	root := t.TempDir()
	store, err := storage.NewJSONLStore(root, "node-a")
	require.NoError(t, err)
	_, err = store.Append(context.Background(), core.Event{
		Type: core.EventIgnoredAdd, ItemID: "tt1234567", Payload: core.EventPayloadData{},
	})
	require.NoError(t, err)
	compacted, err := store.Compact(context.Background(), true, 1)
	require.NoError(t, err)
	require.True(t, compacted)
	snapshot, err := storage.ReadSnapshot(root)
	require.NoError(t, err)
	firstID := snapshot.SnapshotID
	firstTimestamp := snapshot.Timestamp

	_, err = store.Append(context.Background(), core.Event{
		Type: core.EventIgnoredAdd, ItemID: "tt1234567", Payload: core.EventPayloadData{},
	})
	require.NoError(t, err)
	_, err = store.Compact(context.Background(), true, 1)
	require.NoError(t, err)
	snapshot, err = storage.ReadSnapshot(root)
	require.NoError(t, err)
	require.Equal(t, firstID, snapshot.SnapshotID)
	require.Equal(t, firstTimestamp, snapshot.Timestamp)
}

func TestValidateEvent(t *testing.T) {
	base := func() core.Event {
		return core.Event{
			ID: "event", Lamport: 1, Sequence: 1, Timestamp: time.Now().UTC(),
			NodeID: "node-a", Type: core.EventIgnoredAdd, ItemID: "tt1234567",
			Payload: core.EventPayloadData{},
		}
	}

	for _, tc := range []struct {
		name    string
		mutate  func(*core.Event)
		wantErr string
	}{
		{"valid", func(*core.Event) {}, ""},
		// A custom order is global, so it is the one event without an item id.
		{"custom order without item", func(e *core.Event) {
			e.Type, e.ItemID = core.EventCustomOrderSet, ""
			e.Payload = core.EventPayloadData{core.EventOrderKey: jsontext.Value("[]")}
		}, ""},
		{"missing id", func(e *core.Event) { e.ID = "" }, "event id is required"},
		{"zero lamport", func(e *core.Event) { e.Lamport = 0 }, "lamport"},
		{"zero sequence", func(e *core.Event) { e.Sequence = 0 }, "sequence"},
		{"zero timestamp", func(e *core.Event) { e.Timestamp = time.Time{} }, "timestamp is required"},
		{"unsafe node", func(e *core.Event) { e.NodeID = "../outside" }, "invalid event node id"},
		{"missing type", func(e *core.Event) { e.Type = "" }, "event type is required"},
		{"item event without media id", func(e *core.Event) { e.ItemID = "" }, "invalid media id"},
		{"nil payload", func(e *core.Event) { e.Payload = nil }, "event payload is required"},
	} {
		t.Run(tc.name, func(t *testing.T) {
			event := base()
			tc.mutate(&event)
			err := core.ValidateEvent(event)
			if tc.wantErr == "" {
				require.NoError(t, err)
				return
			}
			require.ErrorContains(t, err, tc.wantErr)
		})
	}
}

func TestJSONLStoreAppendBroadcastsAChange(t *testing.T) {
	store, err := storage.NewJSONLStore(t.TempDir(), "node-a")
	require.NoError(t, err)
	subscription := core.GlobalHub.Subscribe()
	defer core.GlobalHub.Unsubscribe(subscription)

	_, err = store.Append(context.Background(), core.Event{
		Type: core.EventIgnoredAdd, ItemID: "tt1234567", Payload: core.EventPayloadData{},
	})
	require.NoError(t, err)
	<-subscription
	currentRevision, err := store.Revision(context.Background())
	require.NoError(t, err)
	require.NotEmpty(t, currentRevision)
}

func TestDeletedShowsRemainDeletedAcrossReplayAndSnapshot(t *testing.T) {
	store, err := storage.NewJSONLStore(t.TempDir(), "node-a")
	require.NoError(t, err)
	showPayload, err := json.Marshal(core.MediaItem{ID: "tt1234567", Title: "Example"})
	require.NoError(t, err)
	_, err = store.Append(context.Background(), core.Event{
		Type: core.EventItemUpsert, ItemID: "tt1234567",
		Payload: core.EventPayloadData{core.ItemUpsertItemKey: showPayload, core.ItemUpsertPartialKey: jsontext.Value("false")},
	})
	require.NoError(t, err)
	_, err = store.Append(context.Background(), core.Event{
		Type: core.EventItemDeleted, ItemID: "tt1234567",
	})
	require.NoError(t, err)

	state, err := store.LoadState(context.Background())
	require.NoError(t, err)
	require.NotContains(t, state.Items, "tt1234567")
	require.NotNil(t, state.Trash["tt1234567"].IsDeleted)
	require.True(t, *state.Trash["tt1234567"].IsDeleted)

	snapshot := storage.SnapshotFromState(state)
	restored := storage.StateFromSnapshot(snapshot)
	require.NotNil(t, restored.Trash["tt1234567"].IsDeleted)
	require.True(t, *restored.Trash["tt1234567"].IsDeleted)
}

func TestShowUpsertMergesChangedFieldsAndHonorsClears(t *testing.T) {
	initial, err := json.Marshal(core.MediaItem{
		ID: "tt1234567", Title: "Example", Notes: ptr("keep me"),
		Progress: ptr(uint32(4)),
	})
	require.NoError(t, err)
	updatedNotes := jsontext.Value(`{"notes":"updated"}`)
	clearNotes := jsontext.Value(`{"notes":null}`)
	events := make([]core.Event, 0, 3)
	events = append(events,
		core.Event{ID: "initial", Lamport: 1, Type: core.EventItemUpsert, ItemID: "tt1234567", Payload: core.EventPayloadData{core.ItemUpsertItemKey: initial, core.ItemUpsertPartialKey: jsontext.Value("false")}},
		core.Event{ID: "notes", Lamport: 2, Type: core.EventItemUpsert, ItemID: "tt1234567", Payload: core.EventPayloadData{core.ItemUpsertItemKey: updatedNotes, core.ItemUpsertPartialKey: jsontext.Value("true")}},
	)
	state, err := core.ReplayEvents(events)
	require.NoError(t, err)
	show := state.Items["tt1234567"]
	require.NotNil(t, show.Notes)
	require.Equal(t, "updated", *show.Notes)
	require.NotNil(t, show.Progress)
	require.Equal(t, uint32(4), *show.Progress)

	events = append(events, core.Event{
		ID: "clear-notes", Lamport: 3, Type: core.EventItemUpsert, ItemID: "tt1234567",
		Payload: core.EventPayloadData{core.ItemUpsertItemKey: clearNotes, core.ItemUpsertPartialKey: jsontext.Value("true")},
	})
	state, err = core.ReplayEvents(events)
	require.NoError(t, err)
	require.Nil(t, state.Items["tt1234567"].Notes)
	require.Equal(t, uint32(4), *state.Items["tt1234567"].Progress)
}

func TestReplaySurvivesConcurrentDeleteAndWatch(t *testing.T) {
	initial, err := json.Marshal(core.MediaItem{
		ID: "tt1234567", Title: "Example", AddedAt: time.Date(2026, 10, 19, 12, 0, 0, 0, time.UTC),
	})
	require.NoError(t, err)
	watchedAt := time.Date(2026, 10, 19, 13, 0, 0, 0, time.UTC)
	state, err := core.ReplayEvents([]core.Event{
		{ID: "upsert", Lamport: 1, Type: core.EventItemUpsert, ItemID: "tt1234567", Payload: core.EventPayloadData{core.ItemUpsertItemKey: initial, core.ItemUpsertPartialKey: jsontext.Value("false")}},
		{ID: "delete", Lamport: 2, Type: core.EventItemDeleted, ItemID: "tt1234567"},
		{ID: "watch", Lamport: 3, Type: core.EventItemProgressSet, ItemID: "tt1234567", Timestamp: watchedAt, Payload: core.EventPayloadData{core.EventCompletedKey: jsontext.Value("true")}},
	})
	require.NoError(t, err)
	require.NotContains(t, state.Items, "tt1234567")
	show := state.Trash["tt1234567"]
	require.Equal(t, "Example", show.Title)
	require.NotNil(t, show.CompletedAt)
	require.Equal(t, watchedAt, *show.CompletedAt)
}

func TestPartialUpsertOnTrashedShowPreservesFields(t *testing.T) {
	initial, err := json.Marshal(core.MediaItem{
		ID: "tt1234567", Title: "Example", AddedAt: time.Date(2026, 10, 19, 12, 0, 0, 0, time.UTC),
		TvmazeID: ptr(uint64(42)),
	})
	require.NoError(t, err)
	state, err := core.ReplayEvents([]core.Event{
		{ID: "upsert", Lamport: 1, Type: core.EventItemUpsert, ItemID: "tt1234567", Payload: core.EventPayloadData{core.ItemUpsertItemKey: initial, core.ItemUpsertPartialKey: jsontext.Value("false")}},
		{ID: "delete", Lamport: 2, Type: core.EventItemDeleted, ItemID: "tt1234567"},
		{ID: "notes", Lamport: 3, Type: core.EventItemUpsert, ItemID: "tt1234567", Payload: core.EventPayloadData{
			core.ItemUpsertItemKey: jsontext.Value(`{"notes":"remember this"}`), core.ItemUpsertPartialKey: jsontext.Value("true"),
		}},
	})
	require.NoError(t, err)
	show := state.Trash["tt1234567"]
	require.Equal(t, "Example", show.Title)
	require.Equal(t, uint64(42), *show.TvmazeID)
	require.Equal(t, "remember this", *show.Notes)
	require.NotZero(t, show.AddedAt)
}

func TestJSONLStoreSkipsCorruptOrMismatchedJournalEntries(t *testing.T) {
	root := t.TempDir()
	store, err := storage.NewJSONLStore(root, "node-a")
	require.NoError(t, err)
	eventDir := filepath.Join(root, "events")
	require.NoError(t, os.MkdirAll(eventDir, 0o755))
	require.NoError(t, os.WriteFile(filepath.Join(eventDir, "node-a.jsonl"), []byte("not-json\n"), 0o644))
	_, err = store.Load(context.Background())
	require.NoError(t, err)
	state, err := store.LoadState(context.Background())
	require.NoError(t, err)
	require.Empty(t, state.Items)
	require.Equal(t, uint64(1), store.SkippedEventCount())
	_, err = store.Load(context.Background())
	require.NoError(t, err)
	require.Equal(t, uint64(1), store.SkippedEventCount(), "a raw journal load must not erase the replay report")
	compacted, err := store.Compact(context.Background(), true, 100)
	require.NoError(t, err)
	require.False(t, compacted, "the threshold keeps this compaction a no-op")
	require.Equal(t, uint64(1), store.SkippedEventCount(), "a no-op compaction must preserve the replay report")
}

func TestNewJSONLStoreRejectsUnsafeNodeIDs(t *testing.T) {
	for _, nodeID := range []string{"", "../outside", `node\name`, "node\x00name"} {
		_, err := storage.NewJSONLStore(t.TempDir(), nodeID)
		require.Error(t, err, "node id %q should be rejected", nodeID)
	}
}

func TestCompactionPreservesFollowerJournalAndPostSnapshotEvents(t *testing.T) {
	root := t.TempDir()
	master, err := storage.NewJSONLStore(root, "node-a")
	require.NoError(t, err)
	follower, err := storage.NewJSONLStore(root, "node-b")
	require.NoError(t, err)
	eventDir := filepath.Join(root, "events")
	require.NoError(t, os.MkdirAll(eventDir, 0o755))

	timestamp := time.Date(2026, 10, 19, 12, 0, 0, 0, time.UTC)
	var masterJournal []byte
	for sequence := uint64(1); sequence <= storage.DefaultCompactionSize; sequence++ {
		event := core.Event{
			ID:        fmt.Sprintf("master-%d", sequence),
			Lamport:   sequence,
			Sequence:  sequence,
			Timestamp: timestamp,
			NodeID:    "node-a",
			Type:      core.EventIgnoredAdd,
			ItemID:    "tt1234567",
			Payload:   core.EventPayloadData{},
		}
		encoded, marshalErr := json.Marshal(event)
		require.NoError(t, marshalErr)
		masterJournal = append(masterJournal, encoded...)
		masterJournal = append(masterJournal, '\n')
	}
	require.NoError(t, os.WriteFile(filepath.Join(eventDir, "node-a.jsonl"), masterJournal, 0o644))
	followerEvent := core.Event{
		ID: "follower-1", Lamport: 1, Sequence: 1, Timestamp: timestamp,
		NodeID: "node-b", Type: core.EventIgnoredAdd, ItemID: "tt7654321",
		Payload: core.EventPayloadData{},
	}
	followerData, err := json.Marshal(followerEvent)
	require.NoError(t, err)
	require.NoError(t, os.WriteFile(filepath.Join(eventDir, "node-b.jsonl"), append(followerData, '\n'), 0o644))

	compacted, err := master.Compact(context.Background(), true, storage.DefaultCompactionSize)
	require.NoError(t, err)
	require.True(t, compacted)
	snapshot, err := storage.ReadSnapshot(root)
	require.NoError(t, err)
	require.Equal(t, uint64(storage.DefaultCompactionSize), snapshot.CompactedOffsets["node-a"])
	require.Equal(t, uint64(1), snapshot.CompactedOffsets["node-b"])

	masterData, err := os.ReadFile(filepath.Join(eventDir, "node-a.jsonl"))
	require.NoError(t, err)
	require.NotEmpty(t, masterData, "compaction must never delete journal lines")
	require.Equal(t, storage.DefaultCompactionSize, len(strings.Split(strings.TrimSpace(string(masterData)), "\n")), "all master events stay replayable")
	followerData, err = os.ReadFile(filepath.Join(eventDir, "node-b.jsonl"))
	require.NoError(t, err)
	require.NotEmpty(t, followerData)

	_, err = follower.Append(context.Background(), core.Event{
		Type: core.EventIgnoredAdd, ItemID: "tt7654322", Payload: core.EventPayloadData{},
	})
	require.NoError(t, err)
	state, err := follower.LoadState(context.Background())
	require.NoError(t, err)
	_, firstIgnored := state.Ignored["tt7654321"]
	_, laterIgnored := state.Ignored["tt7654322"]
	require.True(t, firstIgnored)
	require.True(t, laterIgnored)
	events, err := follower.Load(context.Background())
	require.NoError(t, err)
	require.Len(t, events, storage.DefaultCompactionSize+2)
	require.Equal(t, uint64(2), events[len(events)-1].Sequence)
}

func pruneJournalWithTestLeases(root, nodeID, leases string, retired bool) error {
	return storage.PruneJournalWithLease(root, nodeID, retired, func() ([]byte, error) {
		return os.ReadFile(filepath.Join(leases, "leases", nodeID+".json"))
	})
}

func TestPruneJournalRequiresCompactionAndExpiredLease(t *testing.T) {
	root := t.TempDir()
	store, err := storage.NewJSONLStore(root, "old-node")
	require.NoError(t, err)
	_, err = store.Append(context.Background(), core.Event{
		Type: core.EventIgnoredAdd, ItemID: "tt1234567", Payload: core.EventPayloadData{},
	})
	require.NoError(t, err)
	require.ErrorContains(t, pruneJournalWithTestLeases(root, "old-node", root, false), "not compacted")

	compacted, err := store.Compact(context.Background(), true, 1)
	require.NoError(t, err)
	require.True(t, compacted)
	_, err = core.RenewLease(root, "old-node", 100, time.Now().Add(-10*time.Hour))
	require.NoError(t, err)
	require.NoError(t, pruneJournalWithTestLeases(root, "old-node", root, false))
	require.NoFileExists(t, filepath.Join(root, "events", "old-node.jsonl"))
	archiveEntries, err := os.ReadDir(filepath.Join(root, "events", "archive", "old-node"))
	require.NoError(t, err)
	require.Len(t, archiveEntries, 1)
	archived, err := os.ReadFile(filepath.Join(root, "events", "archive", "old-node", archiveEntries[0].Name()))
	require.NoError(t, err)
	require.Contains(t, string(archived), "tt1234567", "pruned journals must be archived, not deleted")

	// Remaining archives must rebuild state when the snapshot is gone.
	require.NoError(t, os.Remove(filepath.Join(root, core.SnapshotFilename)))
	rebuilt, err := storage.NewJSONLStore(root, "node-a")
	require.NoError(t, err)
	state, err := rebuilt.LoadState(context.Background())
	require.NoError(t, err)
	_, ignored := state.Ignored["tt1234567"]
	require.True(t, ignored, "archived journals must be replayed when the snapshot is gone")

	// The archived node must continue after its archived sequence.
	archivedNode, err := storage.NewJSONLStore(root, "old-node")
	require.NoError(t, err)
	next, err := archivedNode.Append(context.Background(), core.Event{
		Type: core.EventIgnoredAdd, ItemID: "tt7654321", Payload: core.EventPayloadData{},
	})
	require.NoError(t, err)
	require.Equal(t, uint64(2), next.Sequence, "sequence must continue after the highest archived sequence")
}

// Successive prunes must keep separate archive files.
func TestPruneJournalNeverOverwritesPreviousArchives(t *testing.T) {
	root := t.TempDir()
	store, err := storage.NewJSONLStore(root, "old-node")
	require.NoError(t, err)
	appendCompactPrune := func(imdbID string) {
		t.Helper()
		_, err := store.Append(context.Background(), core.Event{
			Type: core.EventIgnoredAdd, ItemID: imdbID, Payload: core.EventPayloadData{},
		})
		require.NoError(t, err)
		compacted, err := store.Compact(context.Background(), true, 1)
		require.NoError(t, err)
		require.True(t, compacted)
		_, err = core.RenewLease(root, "old-node", 100, time.Now().Add(-10*time.Hour))
		require.NoError(t, err)
		require.NoError(t, pruneJournalWithTestLeases(root, "old-node", root, false))
	}
	appendCompactPrune("tt1111111")
	appendCompactPrune("tt2222222")

	require.NoFileExists(t, filepath.Join(root, "events", "old-node.jsonl"))
	entries, err := os.ReadDir(filepath.Join(root, "events", "archive", "old-node"))
	require.NoError(t, err)
	require.Len(t, entries, 2, "each prune must keep its own archive file")
	archived := ""
	for _, entry := range entries {
		data, err := os.ReadFile(filepath.Join(root, "events", "archive", "old-node", entry.Name()))
		require.NoError(t, err)
		archived += string(data)
	}
	require.Contains(t, archived, "tt1111111")
	require.Contains(t, archived, "tt2222222")
}

// A retired node has no lease left to prove it is gone; the operator confirms
// that explicitly, and that confirmation is the only way to prune without
// lease evidence.
func TestPruneJournalAllowsARetiredNodeWithoutLeaseEvidence(t *testing.T) {
	root := t.TempDir()
	store, err := storage.NewJSONLStore(root, "old-node")
	require.NoError(t, err)
	_, err = store.Append(context.Background(), core.Event{
		Type: core.EventIgnoredAdd, ItemID: "tt1234567", Payload: core.EventPayloadData{},
	})
	require.NoError(t, err)
	_, err = store.Compact(context.Background(), true, 1)
	require.NoError(t, err)

	require.NoError(t, pruneJournalWithTestLeases(root, "old-node", t.TempDir(), true))
	require.NoFileExists(t, filepath.Join(root, "events", "old-node.jsonl"))
}

func TestPruneJournalRefusesActiveLease(t *testing.T) {
	root := t.TempDir()
	store, err := storage.NewJSONLStore(root, "active-node")
	require.NoError(t, err)
	_, err = store.Append(context.Background(), core.Event{
		Type: core.EventIgnoredAdd, ItemID: "tt1234567", Payload: core.EventPayloadData{},
	})
	require.NoError(t, err)
	_, err = store.Compact(context.Background(), true, 1)
	require.NoError(t, err)
	_, err = core.RenewLease(root, "active-node", 100, time.Now())
	require.NoError(t, err)
	require.ErrorContains(t, pruneJournalWithTestLeases(root, "active-node", root, false), "active node")
}

// The lease is read by filename, so a synced election repository can hold one
// node's lease under another node's name. An expired lease that belongs to a
// different host is no evidence that this journal's node is gone.
func TestPruneJournalRefusesAForeignLease(t *testing.T) {
	root := t.TempDir()
	store, err := storage.NewJSONLStore(root, "old-node")
	require.NoError(t, err)
	_, err = store.Append(context.Background(), core.Event{
		Type: core.EventIgnoredAdd, ItemID: "tt1234567", Payload: core.EventPayloadData{},
	})
	require.NoError(t, err)
	_, err = store.Compact(context.Background(), true, 1)
	require.NoError(t, err)

	expired := time.Now().Add(-10 * time.Hour).UTC().Truncate(time.Second)
	foreign, err := core.MarshalIndent(core.Lease{Hostname: "live-node", ExpiresAt: expired})
	require.NoError(t, err)
	require.NoError(t, os.MkdirAll(filepath.Join(root, "leases"), 0o755))
	require.NoError(t, os.WriteFile(filepath.Join(root, "leases", "old-node.json"), foreign, 0o644))

	require.ErrorContains(t, pruneJournalWithTestLeases(root, "old-node", root, false),
		"mismatched lease hostname")
	require.FileExists(t, filepath.Join(root, "events", "old-node.jsonl"),
		"a foreign lease must never archive another node's journal")
}

func TestPruneJournalReadsLeaseFromElectionRepository(t *testing.T) {
	root, leaseRepo := t.TempDir(), t.TempDir()
	store, err := storage.NewJSONLStore(root, "active-node")
	require.NoError(t, err)
	_, err = store.Append(context.Background(), core.Event{Type: core.EventIgnoredAdd, ItemID: "tt1234567", Payload: core.EventPayloadData{}})
	require.NoError(t, err)
	_, err = store.Compact(context.Background(), true, 1)
	require.NoError(t, err)
	_, err = core.RenewLease(leaseRepo, "active-node", 100, time.Now())
	require.NoError(t, err)
	require.ErrorContains(t, pruneJournalWithTestLeases(root, "active-node", t.TempDir(), false), "without lease evidence")
	require.ErrorContains(t, pruneJournalWithTestLeases(root, "active-node", leaseRepo, false), "active node")
}

// A null sidecar is valid JSON and must be treated as empty.
func TestNullDerivedMetadataFileIsTreatedAsEmpty(t *testing.T) {
	root := t.TempDir()
	require.NoError(t, os.WriteFile(filepath.Join(root, storage.DerivedMetadataFilename), []byte("null\n"), 0o644))

	store, err := storage.NewJSONLStore(root, "node-a")
	require.NoError(t, err)
	require.NotPanics(t, func() {
		require.NoError(t, store.SaveDerivedMetadata(context.Background(), core.MediaItem{
			ID:    "tt1234567",
			Title: "Null Sidecar",
		}))
	})

	metadata, err := storage.ReadDerivedMetadata(root)
	require.NoError(t, err)
	require.Contains(t, metadata, "tt1234567")
}

// A synced dotfiles repo can deliver a TVMaze sidecar written by a host whose
// TVMaze view lags. For a title whose seasons AniList decides, applying it
// blindly rolled total_units back, which reads as "nothing behind" and silently
// suppresses every premiere alert for that show. The sidecar may still supply
// what AniList does not own (synopsis, TVMaze id).
func TestStaleSidecarCannotRollBackAniListSeasons(t *testing.T) {
	store := setupEventStoreTest(t)
	baseDir := store.RootDir

	storage.SaveItem(core.MediaItem{
		ID: "tt_sidecar_anime", Type: core.MediaTypeTV, Title: "Sidecar Anime",
		Progress: ptr(uint32(2)), TotalUnits: ptr(uint32(3)), Status: statusPtr(core.MediaStatusAiring),
		NextReleaseUnit: ptr(uint32(3)),
	})
	require.NoError(t, app.SaveWatchOrderRecord(baseDir, watchorder.WatchOrderRecord{
		AniListID:   99,
		WatchlistID: "tt_sidecar_anime",
		Title:       "Sidecar Anime",
		Items: []watchorder.WatchOrderStoredEntry{
			watchorder.EntryFromNode(watchorder.WatchOrderNode{
				ID: 1, TitleEnglish: "Sidecar Anime",
				Format: anilist.MediaFormatTv, Status: anilist.MediaStatusFinished, StartDate: "2024-01-01",
			},
				watchorder.WatchOrderSectionMain, 0, false, "tt_sidecar_anime"),
			watchorder.EntryFromNode(watchorder.WatchOrderNode{
				ID: 2, TitleEnglish: "Sidecar Anime Season 2",
				Format: anilist.MediaFormatTv, Status: anilist.MediaStatusFinished, StartDate: "2025-10-01",
			},
				watchorder.WatchOrderSectionMain, 0, false, ""),
			watchorder.EntryFromNode(watchorder.WatchOrderNode{
				ID: 3, TitleEnglish: "Sidecar Anime Season 3",
				Format: anilist.MediaFormatTv, Status: anilist.MediaStatusReleasing, StartDate: "2026-10-01",
			},
				watchorder.WatchOrderSectionMain, 0, false, ""),
		},
	}))

	// A plain show with no watch order: TVMaze is its only source, so the
	// sidecar keeps deciding its season count.
	storage.SaveItem(core.MediaItem{
		ID: "tt_sidecar_plain", Type: core.MediaTypeTV, Title: "Plain Show",
		TotalUnits: ptr(uint32(2)),
	})

	sidecar := `{
		"tt_sidecar_anime": {"latest_season": 1, "next_air_date": "2020-01-01",
			"tvmaze_id": 424242, "synopsis": "Synced synopsis.",
			"updated_at": "2026-01-01T00:00:00Z"},
		"tt_sidecar_plain": {"latest_season": 5, "tvmaze_id": 515151,
			"updated_at": "2026-01-01T00:00:00Z"}
	}`
	require.NoError(t, os.WriteFile(filepath.Join(baseDir, storage.DerivedMetadataFilename),
		[]byte(sidecar), 0o644))

	store.InvalidateCache()

	anime := storage.GetItem("tt_sidecar_anime")
	require.NotNil(t, anime)
	require.NotNil(t, anime.TotalUnits)
	require.Equal(t, uint32(3), *anime.TotalUnits,
		"a lagging sidecar must not roll back the AniList season count")
	require.Nil(t, anime.NextReleaseDate, "nor arm a stale release date")
	require.NotNil(t, anime.NextReleaseUnit)
	require.Equal(t, uint32(3), *anime.NextReleaseUnit)
	require.Equal(t, "Airing", lo.FromPtr(anime.Status))
	require.NotNil(t, anime.TvmazeID)
	require.Equal(t, uint64(424242), *anime.TvmazeID)
	require.Equal(t, "Synced synopsis.", lo.FromPtr(anime.Synopsis))

	plain := storage.GetItem("tt_sidecar_plain")
	require.NotNil(t, plain)
	require.NotNil(t, plain.TotalUnits)
	require.Equal(t, uint32(5), *plain.TotalUnits,
		"without a watch order the sidecar still owns the count")
	require.Equal(t, uint64(515151), lo.FromPtr(plain.TvmazeID))
}

func TestRemovedGenreTagIsNotRepopulated(t *testing.T) {
	store := setupEventStoreTest(t)
	baseDir := store.RootDir

	storage.SaveItem(core.MediaItem{ID: "tt_tag_overrides", Type: core.MediaTypeTV, Title: "Tag Overrides"})
	sidecar := `{"tt_tag_overrides": {"genres": ["Drama", "Comedy"],
		"genre_tags": ["DRAMA", "COMEDY"], "latest_season": 2}}`
	require.NoError(t, os.WriteFile(filepath.Join(baseDir, storage.DerivedMetadataFilename),
		[]byte(sidecar), 0o644))
	store.InvalidateCache()

	item := storage.GetItem("tt_tag_overrides")
	require.NotNil(t, item)
	require.Equal(t, []string{"DRAMA", "COMEDY"}, lo.FromPtr(item.Tags))

	require.NoError(t, storage.UpdateTags("tt_tag_overrides", core.UpdateTagsPayload{Tags: []string{"COMEDY"}}))
	store.InvalidateCache()
	item = storage.GetItem("tt_tag_overrides")
	require.NotNil(t, item)
	require.Equal(t, []string{"COMEDY"}, lo.FromPtr(item.Tags),
		"a genre tag deleted by hand must not be merged back")

	// A metadata rewrite rebuilds the sidecar entry from the item; the override
	// is not provider data and has to survive that.
	require.NoError(t, store.SaveDerivedMetadata(context.Background(), *item))
	store.InvalidateCache()
	item = storage.GetItem("tt_tag_overrides")
	require.NotNil(t, item)
	require.Equal(t, []string{"COMEDY"}, lo.FromPtr(item.Tags))

	// Adding the tag back lifts the override: the provider owns it again.
	require.NoError(t, storage.UpdateTags("tt_tag_overrides", core.UpdateTagsPayload{Tags: []string{"COMEDY", "DRAMA"}}))
	store.InvalidateCache()
	item = storage.GetItem("tt_tag_overrides")
	require.NotNil(t, item)
	require.Equal(t, []string{"COMEDY", "DRAMA"}, lo.FromPtr(item.Tags))
	overrides, err := store.TagOverrides(context.Background(), "tt_tag_overrides")
	require.NoError(t, err)
	require.Empty(t, overrides)

	// Removing a tag the providers never supplied is a plain edit, not an
	// override of anything they would add back.
	require.NoError(t, storage.UpdateTags("tt_tag_overrides",
		core.UpdateTagsPayload{Tags: []string{"COMEDY", "DRAMA", "PERSONAL"}}))
	require.NoError(t, storage.UpdateTags("tt_tag_overrides", core.UpdateTagsPayload{Tags: []string{"COMEDY", "DRAMA"}}))
	overrides, err = store.TagOverrides(context.Background(), "tt_tag_overrides")
	require.NoError(t, err)
	require.Empty(t, overrides)
}
