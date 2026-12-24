package watchlist

import (
	"context"
	"encoding/json/jsontext"
	"fmt"
	"testing"
	"time"

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	storage "github.com/actions-bot-builder/dotfiles/watchlistd/storage"
	"github.com/stretchr/testify/require"
)

func TestInvalidCustomOrderDoesNotPartiallyMutateReplayState(t *testing.T) {
	state := core.EmptyWatchlistState()
	good := core.Event{ID: "good", Type: core.EventCustomOrderSet, Payload: core.EventPayloadData{core.EventOrderKey: jsontext.Value(`["a","b"]`)}}
	bad := core.Event{ID: "bad", Type: core.EventCustomOrderSet, Payload: core.EventPayloadData{core.EventOrderKey: jsontext.Value(`["c",123]`)}}
	replayed, refused := core.ReplayEventsIntoStateDetailed(&state, []core.Event{good, bad})
	require.Equal(t, uint64(1), replayed)
	require.Contains(t, refused, "bad")
	require.Equal(t, []string{"a", "b"}, state.CustomOrder)
}

func TestDeferredPartialEditsApplyOnceBaseExists(t *testing.T) {
	t.Run("refused partial survives compaction", func(t *testing.T) {
		root := t.TempDir()
		writeJournalEventsForTest(t, root, "node-b", core.Event{
			ID: "delta", Lamport: 2, Sequence: 1, Timestamp: regressionTimestamp,
			NodeID: "node-b", Type: core.EventItemUpsert, ItemID: "tt1234567",
			Payload: partialNotePayload("remember me"),
		})

		store := mustStore(t, root, "node-a")
		state := loadState(t, store)
		require.NotContains(t, state.Items, "tt1234567")
		require.Equal(t, uint64(1), store.SkippedEventCount())

		compacted, err := store.Compact(context.Background(), true, 1)
		require.NoError(t, err)
		require.True(t, compacted)
		snapshot, err := storage.ReadSnapshot(root)
		require.NoError(t, err)
		require.Zero(t, snapshot.CompactedOffsets["node-b"], "refused events must not be compacted away")
		require.Zero(t, snapshot.Lamport, "refused events must not raise the snapshot Lamport")

		writeJournalEventsForTest(t, root, "node-a", core.Event{
			ID: "base", Lamport: 1, Sequence: 1, Timestamp: regressionTimestamp,
			NodeID: "node-a", Type: core.EventItemUpsert, ItemID: "tt1234567",
			Payload: upsertPayload(t, core.MediaItem{ID: "tt1234567", Title: "Base", AddedAt: regressionTimestamp}),
		})

		store.InvalidateCache()
		state = loadState(t, store)
		require.Equal(t, "Base", state.Items["tt1234567"].Title)
		require.Equal(t, "remember me", *state.Items["tt1234567"].Notes,
			"retried delta must be applied once its base exists")
	})

	t.Run("dependency applies within one load", func(t *testing.T) {
		root := t.TempDir()
		// The lower-Lamport offline partial replays before the later base.
		writeJournalEventsForTest(t, root, "node-b", core.Event{
			ID: "delta", Lamport: 1, Sequence: 1, Timestamp: regressionTimestamp,
			NodeID: "node-b", Type: core.EventItemUpsert, ItemID: "tt1234567",
			Payload: partialNotePayload("remember me"),
		})
		writeJournalEventsForTest(t, root, "node-a", core.Event{
			ID: "base", Lamport: 2, Sequence: 1, Timestamp: regressionTimestamp,
			NodeID: "node-a", Type: core.EventItemUpsert, ItemID: "tt1234567",
			Payload: upsertPayload(t, core.MediaItem{ID: "tt1234567", Title: "Base", AddedAt: regressionTimestamp}),
		})

		store := mustStore(t, root, "node-a")
		state := loadState(t, store)
		require.Equal(t, "Base", state.Items["tt1234567"].Title)
		require.Equal(t, "remember me", *state.Items["tt1234567"].Notes,
			"dependent partial edit must apply in the same load")
		require.Zero(t, store.SkippedEventCount(), "a retried event is not a skipped event")

		compacted, err := store.Compact(context.Background(), true, 1)
		require.NoError(t, err)
		require.True(t, compacted)
		snapshot, err := storage.ReadSnapshot(root)
		require.NoError(t, err)
		require.Equal(t, uint64(1), snapshot.CompactedOffsets["node-a"])
		require.Equal(t, uint64(1), snapshot.CompactedOffsets["node-b"])
	})
}

// writeAmbiguousDuplicateSequenceStore builds a snapshot whose offset hides a
// refused duplicate.
func writeAmbiguousDuplicateSequenceStore(t *testing.T) string {
	t.Helper()
	root := t.TempDir()
	require.NoError(t, storage.WriteSnapshot(root, core.Snapshot{
		SchemaVersion:    storage.SnapshotSchemaVersion,
		Timestamp:        regressionTimestamp.Format(time.RFC3339Nano),
		Lamport:          2,
		CompactedOffsets: map[string]uint64{"node-a": 2},
		Items:            []core.MediaItem{{ID: "tt2000001", Title: "Applied", AddedAt: regressionTimestamp}},
		Ignored:          []string{"tt2000002"},
	}))
	writeJournalEventsForTest(t, root, "node-a",
		core.Event{
			ID: "base-a", Lamport: 1, Sequence: 1, Timestamp: regressionTimestamp,
			NodeID: "node-a", Type: core.EventItemUpsert, ItemID: "tt2000001",
			Payload: upsertPayload(t, core.MediaItem{ID: "tt2000001", Title: "Applied", AddedAt: regressionTimestamp}),
		},
		core.Event{
			ID: "applied-ignored", Lamport: 2, Sequence: 2, Timestamp: regressionTimestamp,
			NodeID: "node-a", Type: core.EventIgnoredAdd, ItemID: "tt2000002",
			Payload: core.EventPayloadData{},
		},
		core.Event{
			ID: "refused-partial", Lamport: 3, Sequence: 2, Timestamp: regressionTimestamp,
			NodeID: "node-a", Type: core.EventItemUpsert, ItemID: "tt2000003",
			Payload: partialNotePayload("remember me"),
		},
	)
	return root
}

func appendRefusedPartialBase(t *testing.T, store *storage.JSONLStore) {
	t.Helper()
	_, err := store.Append(context.Background(), core.Event{
		Timestamp: regressionTimestamp.Add(time.Hour),
		Type:      core.EventItemUpsert,
		ItemID:    "tt2000003",
		Payload: upsertPayload(t, core.MediaItem{
			ID: "tt2000003", Title: "Base", AddedAt: regressionTimestamp.Add(time.Hour),
		}),
	})
	require.NoError(t, err)
}

func requireRefusedPartialApplied(t *testing.T, store *storage.JSONLStore) {
	t.Helper()
	store.InvalidateCache()
	show, ok := loadState(t, store).Items["tt2000003"]
	require.True(t, ok, "the refused partial event must not be hidden by the compacted offset")
	require.Equal(t, "Base", show.Title)
	require.Equal(t, "remember me", *show.Notes)
}

// A duplicated sequence under the snapshot offset must still retry the refused event.
func TestDuplicateSequenceCoveredBySnapshotStillRetriesRefusedEvent(t *testing.T) {
	root := writeAmbiguousDuplicateSequenceStore(t)
	store := mustStore(t, root, "node-a")

	state := loadState(t, store)
	require.Contains(t, state.Items, "tt2000001")
	require.Contains(t, state.Ignored, "tt2000002")
	require.NotContains(t, state.Items, "tt2000003")
	require.Equal(t, uint64(1), store.SkippedEventCount(),
		"the refused duplicate must be replayed instead of being treated as compacted")

	compacted, err := store.Compact(context.Background(), true, 1)
	require.NoError(t, err)
	require.True(t, compacted, "ambiguous coverage must be repaired even when the tail is short")
	snapshot, err := storage.ReadSnapshot(root)
	require.NoError(t, err)
	require.Equal(t, uint64(1), snapshot.CompactedOffsets["node-a"],
		"compaction must not advance past a refused duplicate sequence")
	require.Equal(t, uint64(2), snapshot.Lamport, "a refused event must not raise the snapshot Lamport")

	appendRefusedPartialBase(t, store)
	requireRefusedPartialApplied(t, store)
}

// Dependent mutations must wait for a late base but still apply later edits.
func TestDependentEventsWaitForLateBaseWithoutOverridingLaterEdits(t *testing.T) {
	watchedAt := regressionTimestamp.Add(-time.Hour)
	sequence := uint64(0)
	event := func(id string, lamport uint64, eventType core.EventType, imdbID string, payload core.EventPayloadData) core.Event {
		sequence++
		if payload == nil {
			payload = core.EventPayloadData{}
		}
		return core.Event{
			ID: id, Lamport: lamport, Sequence: sequence, Timestamp: regressionTimestamp,
			NodeID: "node-b", Type: eventType, ItemID: imdbID, Payload: payload,
		}
	}
	fullBase := func(id, title string, lamport uint64, mutate func(*core.MediaItem)) core.Event {
		show := core.MediaItem{ID: id, Title: title, AddedAt: regressionTimestamp}
		if mutate != nil {
			mutate(&show)
		}
		return event("base-"+id, lamport, core.EventItemUpsert, id, upsertPayload(t, show))
	}

	events := []core.Event{
		// Watched sorts before its base and must survive.
		event("watch", 1, core.EventItemProgressSet, "tt7100001", core.EventPayloadData{
			core.EventProgressKey: mustJSON(t, 2), core.EventCompletedKey: mustJSON(t, true),
		}),
		fullBase("tt7100001", "Watched", 2, nil),

		// Unwatched sorts before the base that introduces the watched fields.
		event("unwatch", 1, core.EventItemProgressSet, "tt7100002", core.EventPayloadData{
			core.EventProgressKey: jsontext.Value("null"), core.EventCompletedKey: mustJSON(t, false),
		}),
		fullBase("tt7100002", "Unwatched", 2, func(show *core.MediaItem) {
			show.CompletedAt = &watchedAt
			show.Progress = ptr(uint32(2))
		}),

		// Backlog set and clear both sort before their base.
		event("backlog-set", 1, core.EventItemBacklogSet, "tt7100003", core.EventPayloadData{core.EventBacklogKey: mustJSON(t, true)}),
		fullBase("tt7100003", "Backlog Set", 2, nil),
		event("backlog-clear", 1, core.EventItemBacklogSet, "tt7100004", core.EventPayloadData{core.EventBacklogKey: mustJSON(t, false)}),
		fullBase("tt7100004", "Backlog Clear", 2, func(show *core.MediaItem) { show.IsBacklog = ptr(true) }),

		// Delete and restore sort before the base; delete must run first.
		event("delete", 1, core.EventItemDeleted, "tt7100005", nil),
		fullBase("tt7100005", "Deleted", 2, nil),
		event("delete-before-base", 1, core.EventItemDeleted, "tt7100006", nil),
		event("restore-before-base", 2, core.EventItemRestored, "tt7100006", nil),
		fullBase("tt7100006", "Restored", 3, nil),

		// A stale watch must not override the newer unwatch.
		event("stale-watch", 1, core.EventItemProgressSet, "tt7100007", core.EventPayloadData{
			core.EventProgressKey: mustJSON(t, 1), core.EventCompletedKey: mustJSON(t, true),
		}),
		event("later-unwatch", 2, core.EventItemProgressSet, "tt7100007", core.EventPayloadData{
			core.EventProgressKey: jsontext.Value("null"), core.EventCompletedKey: mustJSON(t, false),
		}),
		fullBase("tt7100007", "Later Unwatch", 3, nil),
	}

	state, err := core.ReplayEvents(events)
	require.NoError(t, err)

	watched := state.Items["tt7100001"]
	require.Equal(t, uint32(2), *watched.Progress, "watched event must apply after its late base")
	require.True(t, watched.CompletedAt.Equal(regressionTimestamp))

	unwatched := state.Items["tt7100002"]
	require.Nil(t, unwatched.CompletedAt, "unwatched event must apply after its late base")
	require.Nil(t, unwatched.Progress)

	require.True(t, *state.Items["tt7100003"].IsBacklog)
	require.Nil(t, state.Items["tt7100004"].IsBacklog, "backlog clear must apply after its late base")

	require.NotContains(t, state.Items, "tt7100005")
	require.Contains(t, state.Trash, "tt7100005", "delete event must apply after its late base")

	require.Contains(t, state.Items, "tt7100006", "restore must apply after the delete and base that precede it")
	require.NotContains(t, state.Trash, "tt7100006")

	require.Nil(t, state.Items["tt7100007"].CompletedAt, "stale deferred watch must not override a later unwatch")
	require.Nil(t, state.Items["tt7100007"].Progress)
}

// Dependent events must stay retryable across compaction until their base arrives.
func TestRefusedDependentEventsStayRetryableThroughCompaction(t *testing.T) {
	ctx := context.Background()
	dependentEvent := func(sequence uint64, eventType core.EventType, imdbID string, payload core.EventPayloadData) core.Event {
		if payload == nil {
			payload = core.EventPayloadData{}
		}
		return core.Event{
			ID: fmt.Sprintf("%s-%d", eventType, sequence), Lamport: sequence, Sequence: sequence,
			Timestamp: regressionTimestamp, NodeID: "node-b", Type: eventType, ItemID: imdbID, Payload: payload,
		}
	}

	cases := []struct {
		name      string
		dependent []core.Event
		base      core.MediaItem
		assert    func(t *testing.T, state core.WatchlistState)
	}{
		{
			name: "watched",
			dependent: []core.Event{
				dependentEvent(1, core.EventItemProgressSet, "tt7200001", core.EventPayloadData{core.EventProgressKey: jsontext.Value("2"), core.EventCompletedKey: jsontext.Value("true")}),
			},
			base: core.MediaItem{ID: "tt7200001", Title: "Watched", AddedAt: regressionTimestamp},
			assert: func(t *testing.T, state core.WatchlistState) {
				show := state.Items["tt7200001"]
				require.Equal(t, uint32(2), *show.Progress)
				require.True(t, show.CompletedAt.Equal(regressionTimestamp))
			},
		},
		{
			name: "unwatched",
			dependent: []core.Event{
				dependentEvent(1, core.EventItemProgressSet, "tt7200002", core.EventPayloadData{core.EventProgressKey: jsontext.Value("null"), core.EventCompletedKey: jsontext.Value("false")}),
			},
			base: core.MediaItem{
				ID: "tt7200002", Title: "Unwatched", AddedAt: regressionTimestamp,
				CompletedAt: &regressionTimestamp, Progress: ptr(uint32(2)),
			},
			assert: func(t *testing.T, state core.WatchlistState) {
				show := state.Items["tt7200002"]
				require.Nil(t, show.CompletedAt)
				require.Nil(t, show.Progress)
			},
		},
		{
			name: "backlog-set",
			dependent: []core.Event{
				dependentEvent(1, core.EventItemBacklogSet, "tt7200003", core.EventPayloadData{core.EventBacklogKey: jsontext.Value("true")}),
			},
			base: core.MediaItem{ID: "tt7200003", Title: "Backlog", AddedAt: regressionTimestamp},
			assert: func(t *testing.T, state core.WatchlistState) {
				require.True(t, *state.Items["tt7200003"].IsBacklog)
			},
		},
		{
			name: "deleted",
			dependent: []core.Event{
				dependentEvent(1, core.EventItemDeleted, "tt7200004", nil),
			},
			base: core.MediaItem{ID: "tt7200004", Title: "Deleted", AddedAt: regressionTimestamp},
			assert: func(t *testing.T, state core.WatchlistState) {
				require.NotContains(t, state.Items, "tt7200004")
				require.Contains(t, state.Trash, "tt7200004")
			},
		},
		{
			name: "restored",
			dependent: []core.Event{
				dependentEvent(1, core.EventItemDeleted, "tt7200005", nil),
				dependentEvent(2, core.EventItemRestored, "tt7200005", nil),
			},
			base: core.MediaItem{ID: "tt7200005", Title: "Restored", AddedAt: regressionTimestamp},
			assert: func(t *testing.T, state core.WatchlistState) {
				require.Contains(t, state.Items, "tt7200005")
				require.NotContains(t, state.Trash, "tt7200005")
			},
		},
		{
			name: "stale-watch-yields-to-later-unwatch",
			dependent: []core.Event{
				dependentEvent(1, core.EventItemProgressSet, "tt7200006", core.EventPayloadData{core.EventProgressKey: jsontext.Value("1"), core.EventCompletedKey: jsontext.Value("true")}),
				dependentEvent(2, core.EventItemProgressSet, "tt7200006", core.EventPayloadData{core.EventProgressKey: jsontext.Value("null"), core.EventCompletedKey: jsontext.Value("false")}),
			},
			base: core.MediaItem{ID: "tt7200006", Title: "Later Unwatch", AddedAt: regressionTimestamp},
			assert: func(t *testing.T, state core.WatchlistState) {
				show := state.Items["tt7200006"]
				require.Nil(t, show.CompletedAt)
				require.Nil(t, show.Progress)
			},
		},
	}

	for _, testCase := range cases {
		t.Run(testCase.name, func(t *testing.T) {
			root := t.TempDir()
			writeJournalEventsForTest(t, root, "node-b", testCase.dependent...)

			store := mustStore(t, root, "node-a")
			state := loadState(t, store)
			require.NotContains(t, state.Items, testCase.base.ID)
			require.Equal(t, uint64(len(testCase.dependent)), store.SkippedEventCount(),
				"dependent events without a base must be reported as unapplied")

			compacted, err := store.Compact(ctx, true, 1)
			require.NoError(t, err)
			require.True(t, compacted)
			snapshot, err := storage.ReadSnapshot(root)
			require.NoError(t, err)
			require.Zero(t, snapshot.CompactedOffsets["node-b"],
				"the offset must stay before a dependent event that was never applied")
			require.Zero(t, snapshot.Lamport, "an unapplied dependent event must not raise the snapshot Lamport")

			_, err = store.Append(ctx, core.Event{
				Type: core.EventItemUpsert, ItemID: testCase.base.ID,
				// The base has a higher Lamport and must sort after dependents.
				Lamport: uint64(len(testCase.dependent)) + 1,
				Payload: upsertPayload(t, testCase.base),
			})
			require.NoError(t, err)

			store.InvalidateCache()
			state = loadState(t, store)
			testCase.assert(t, state)
			require.Zero(t, store.SkippedEventCount(), "the deferred event must apply once its base exists")

			compacted, err = store.Compact(ctx, true, 1)
			require.NoError(t, err)
			require.True(t, compacted)
			snapshot, err = storage.ReadSnapshot(root)
			require.NoError(t, err)
			require.Equal(t, uint64(len(testCase.dependent)), snapshot.CompactedOffsets["node-b"])
			require.Equal(t, uint64(1), snapshot.CompactedOffsets["node-a"])

			reloaded := mustStore(t, root, "node-a")
			require.Equal(t, state, loadState(t, reloaded),
				"the snapshot written after applying the base must reproduce the journal replay")
			require.Zero(t, reloaded.SkippedEventCount())
		})
	}
}

// Terminal mutations must not block compaction.
func TestDependentMutationsOnPurgedOrAlreadyRemovedShowsAreNoOps(t *testing.T) {
	events := []core.Event{
		{ID: "base", Lamport: 1, Sequence: 1, Timestamp: regressionTimestamp, NodeID: "node-a",
			Type: core.EventItemUpsert, ItemID: "tt7300001",
			Payload: upsertPayload(t, core.MediaItem{ID: "tt7300001", Title: "Lifecycle", AddedAt: regressionTimestamp})},
		{ID: "delete", Lamport: 2, Sequence: 2, Timestamp: regressionTimestamp, NodeID: "node-a",
			Type: core.EventItemDeleted, ItemID: "tt7300001"},
		{ID: "delete-again", Lamport: 3, Sequence: 1, Timestamp: regressionTimestamp, NodeID: "node-b",
			Type: core.EventItemDeleted, ItemID: "tt7300001"},
		{ID: "restore", Lamport: 4, Sequence: 3, Timestamp: regressionTimestamp, NodeID: "node-a",
			Type: core.EventItemRestored, ItemID: "tt7300001"},
		{ID: "restore-again", Lamport: 5, Sequence: 2, Timestamp: regressionTimestamp, NodeID: "node-b",
			Type: core.EventItemRestored, ItemID: "tt7300001"},
		{ID: "purge", Lamport: 6, Sequence: 4, Timestamp: regressionTimestamp, NodeID: "node-a",
			Type: core.EventItemPurged, ItemID: "tt7300001"},
		{ID: "watch-after-purge", Lamport: 7, Sequence: 3, Timestamp: regressionTimestamp, NodeID: "node-b",
			Type: core.EventItemProgressSet, ItemID: "tt7300001",
			Payload: core.EventPayloadData{core.EventProgressKey: jsontext.Value("2")}},
		{ID: "delete-after-purge", Lamport: 8, Sequence: 4, Timestamp: regressionTimestamp, NodeID: "node-b",
			Type: core.EventItemDeleted, ItemID: "tt7300001"},
		{ID: "restore-after-purge", Lamport: 9, Sequence: 5, Timestamp: regressionTimestamp, NodeID: "node-b",
			Type: core.EventItemRestored, ItemID: "tt7300001"},
		{ID: "purge-partial", Lamport: 10, Sequence: 5, Timestamp: regressionTimestamp, NodeID: "node-a",
			Type: core.EventItemPurged, ItemID: "tt7300002"},
		{ID: "partial-after-purge", Lamport: 11, Sequence: 6, Timestamp: regressionTimestamp, NodeID: "node-b",
			Type: core.EventItemUpsert, ItemID: "tt7300002", Payload: partialNotePayload("stale")},
		// Reverse order: a waiting partial becomes terminal when purged later.
		{ID: "partial-before-purge", Lamport: 12, Sequence: 6, Timestamp: regressionTimestamp, NodeID: "node-a",
			Type: core.EventItemUpsert, ItemID: "tt7300003", Payload: partialNotePayload("stale")},
		{ID: "purge-after-partial", Lamport: 13, Sequence: 7, Timestamp: regressionTimestamp, NodeID: "node-a",
			Type: core.EventItemPurged, ItemID: "tt7300003"},
	}

	state := core.EmptyWatchlistState()
	skipped, refused := core.ReplayEventsIntoStateDetailed(&state, events)
	require.Zero(t, skipped, "terminal mutations must not be reported as unappliable")
	require.Empty(t, refused, "purged or already-removed targets must not block compaction")
	require.NotContains(t, state.Items, "tt7300001")
	require.NotContains(t, state.Trash, "tt7300001")
	require.Contains(t, state.Ignored, "tt7300001")
	require.NotContains(t, state.Items, "tt7300002")
	require.NotContains(t, state.Items, "tt7300003")
	require.Contains(t, state.Ignored, "tt7300002")
	require.Contains(t, state.Ignored, "tt7300003")

	updated := storage.AdvanceCompactedOffsets(map[string]uint64{}, events, refused)
	require.Equal(t, uint64(7), updated["node-a"])
	require.Equal(t, uint64(6), updated["node-b"])
}

func TestFullUpsertOnTrashedShowClearsOmittedOptionalFields(t *testing.T) {
	initial := core.MediaItem{
		ID: "tt1234567", Title: "Example", AddedAt: regressionTimestamp,
		Synopsis: ptr("old synopsis"), Type: core.MediaTypeMovie, IsBacklog: ptr(true),
	}
	replacement := core.MediaItem{ID: "tt1234567", Title: "Replaced", AddedAt: regressionTimestamp}

	state, err := core.ReplayEvents([]core.Event{
		{ID: "upsert", Lamport: 1, Type: core.EventItemUpsert, ItemID: "tt1234567", Payload: upsertPayload(t, initial)},
		{ID: "delete", Lamport: 2, Type: core.EventItemDeleted, ItemID: "tt1234567"},
		{ID: "replace", Lamport: 3, Type: core.EventItemUpsert, ItemID: "tt1234567", Payload: upsertPayload(t, replacement)},
	})
	require.NoError(t, err)
	show := state.Trash["tt1234567"]
	require.Equal(t, "Replaced", show.Title)
	require.Nil(t, show.Synopsis)
	require.Nil(t, show.IsBacklog)
	require.True(t, *show.IsDeleted)
}
