package watchlist

import (
	"bytes"
	"context"
	"encoding/json/jsontext"
	"encoding/json/v2"
	"fmt"
	"os"
	"path/filepath"
	"slices"
	"testing"
	"time"

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	storage "github.com/actions-bot-builder/dotfiles/watchlistd/storage"
	"github.com/stretchr/testify/require"
)

func appendIndexedShow(t *testing.T, store *storage.JSONLStore, id, title string, at time.Time) {
	t.Helper()
	payload, err := json.Marshal(core.MediaItem{ID: id, Title: title, AddedAt: at})
	require.NoError(t, err)
	_, err = store.Append(context.Background(), core.Event{
		Type: core.EventItemUpsert, ItemID: id,
		Payload: core.EventPayloadData{core.ItemUpsertItemKey: payload, core.ItemUpsertPartialKey: jsontext.Value("false")},
	})
	require.NoError(t, err)
}

// corruptJournalPreservingStamp makes the file unparseable without changing its
// size or indexed mtime.
func corruptJournalPreservingStamp(t *testing.T, path string) {
	t.Helper()
	index, ok := storage.ReadJournalIndex(path)
	require.True(t, ok, "journal index must exist before corrupting %s", path)
	data, err := os.ReadFile(path)
	require.NoError(t, err)
	corrupt := bytes.ReplaceAll(data, []byte("{"), []byte("X"))
	require.NotEqual(t, data, corrupt)
	require.Len(t, corrupt, len(data))
	require.NoError(t, os.WriteFile(path, corrupt, 0o644))
	stamp := time.Unix(0, index.ModTimeNano)
	require.NoError(t, os.Chtimes(path, stamp, stamp))
}

func TestJournalIndexDoesNotSkipEventsAboveSnapshotOffset(t *testing.T) {
	root := t.TempDir()
	timestamp := time.Date(2026, 10, 19, 12, 0, 0, 0, time.UTC)
	author, err := storage.NewJSONLStore(root, "node-a")
	require.NoError(t, err)
	appendIndexedShow(t, author, "tt1111111", "One", timestamp)
	appendIndexedShow(t, author, "tt2222222", "Two", timestamp)
	compacted, err := author.Compact(context.Background(), true, 1)
	require.NoError(t, err)
	require.True(t, compacted)

	appendIndexedShow(t, author, "tt3333333", "Late", timestamp)
	journalPath := filepath.Join(root, "events", "node-a.jsonl")
	index, ok := storage.ReadJournalIndex(journalPath)
	require.True(t, ok)
	require.Equal(t, uint64(3), index.MaxSequence)

	reader, err := storage.NewJSONLStore(root, "node-b")
	require.NoError(t, err)
	state, err := reader.LoadState(context.Background())
	require.NoError(t, err)
	require.Len(t, state.Items, 3)
	require.Equal(t, "Late", state.Items["tt3333333"].Title)
	require.Zero(t, reader.SkippedEventCount())
}

// A journal appended by another process without an index update must defeat
// the index fast path: otherwise sequence numbers are reused and the external
// event never reaches the state.
func TestStaleJournalIndexFallsBackToFullScan(t *testing.T) {
	root := t.TempDir()
	timestamp := time.Date(2026, 10, 19, 12, 0, 0, 0, time.UTC)
	author, err := storage.NewJSONLStore(root, "node-a")
	require.NoError(t, err)
	appendIndexedShow(t, author, "tt1111111", "One", timestamp)
	appendIndexedShow(t, author, "tt2222222", "Two", timestamp)
	compacted, err := author.Compact(context.Background(), true, 1)
	require.NoError(t, err)
	require.True(t, compacted)

	// Append directly to the journal, bypassing the index refresh.
	external, err := json.Marshal(core.Event{
		ID: "external-event", Lamport: 10, Sequence: 3, Timestamp: timestamp, NodeID: "node-a",
		Type: core.EventItemUpsert, ItemID: "tt4444444",
		Payload: core.EventPayloadData{
			core.ItemUpsertItemKey:    mustJSON(t, core.MediaItem{ID: "tt4444444", Title: "External", AddedAt: timestamp}),
			core.ItemUpsertPartialKey: jsontext.Value("false"),
		},
	})
	require.NoError(t, err)
	journalPath := filepath.Join(root, "events", "node-a.jsonl")
	file, err := os.OpenFile(journalPath, os.O_APPEND|os.O_WRONLY, 0o644)
	require.NoError(t, err)
	_, err = file.Write(append(external, '\n'))
	require.NoError(t, err)
	require.NoError(t, file.Close())

	appended, err := author.Append(context.Background(), core.Event{
		Type: core.EventItemUpsert, ItemID: "tt5555555",
		Payload: core.EventPayloadData{
			core.ItemUpsertItemKey:    mustJSON(t, core.MediaItem{ID: "tt5555555", Title: "Fifth", AddedAt: timestamp}),
			core.ItemUpsertPartialKey: jsontext.Value("false"),
		},
	})
	require.NoError(t, err)
	require.Equal(t, uint64(4), appended.Sequence, "a stale index must not let sequences be reused")

	reader, err := storage.NewJSONLStore(root, "node-b")
	require.NoError(t, err)
	state, err := reader.LoadState(context.Background())
	require.NoError(t, err)
	require.Equal(t, "External", state.Items["tt4444444"].Title)
	require.Equal(t, "Fifth", state.Items["tt5555555"].Title)
	require.Zero(t, reader.SkippedEventCount())
}

// Disjoint live and archived ranges must remain skippable.
func TestDisjointLiveAndArchivedJournalsRemainSkippable(t *testing.T) {
	root := t.TempDir()
	timestamp := time.Date(2026, 10, 19, 12, 0, 0, 0, time.UTC)
	archivePath := filepath.Join(root, "events", "archive", "node-a", "20260101T000000.000000000.jsonl")
	livePath := filepath.Join(root, "events", "node-a.jsonl")
	writeJournalLines(t, archivePath, [][]byte{
		indexedEventLine(t, 1, "tt3000001", timestamp),
		indexedEventLine(t, 2, "tt3000002", timestamp),
	})
	writeJournalLines(t, livePath, [][]byte{
		indexedEventLine(t, 3, "tt3000003", timestamp),
	})
	require.NoError(t, storage.WriteSnapshot(root, core.Snapshot{
		SchemaVersion:    storage.SnapshotSchemaVersion,
		SnapshotID:       "disjoint-files",
		Timestamp:        timestamp.Format(time.RFC3339Nano),
		Lamport:          3,
		CompactedOffsets: map[string]uint64{"node-a": 3},
	}))

	store, err := storage.NewJSONLStore(root, "node-b")
	require.NoError(t, err)
	_, err = store.Load(context.Background())
	require.NoError(t, err)

	sources, found, err := storage.JournalSources(root, true)
	require.NoError(t, err)
	require.True(t, found)
	for _, source := range sources {
		require.True(t, source.Indexed, "every journal must have a fresh identity-bearing index")
	}
	require.True(t, storage.IndexedJournalsAreDisjoint(sources), "disjoint sequence ranges must stay skippable")

	state, err := store.LoadState(context.Background())
	require.NoError(t, err)
	require.Empty(t, state.Ignored)
	require.Zero(t, store.SkippedEventCount())
}

func TestArchivedJournalIndexSkipsCoveredArchives(t *testing.T) {
	root := t.TempDir()
	timestamp := time.Date(2026, 10, 19, 12, 0, 0, 0, time.UTC)
	author, err := storage.NewJSONLStore(root, "node-a")
	require.NoError(t, err)
	appendIndexedShow(t, author, "tt1111111", "One", timestamp)
	appendIndexedShow(t, author, "tt2222222", "Two", timestamp)
	compacted, err := author.Compact(context.Background(), true, 1)
	require.NoError(t, err)
	require.True(t, compacted)
	_, err = core.RenewLease(root, "node-a", 100, timestamp.Add(-10*time.Hour))
	require.NoError(t, err)
	require.NoError(t, pruneJournalWithTestLeases(root, "node-a", root, false))

	entries, err := os.ReadDir(filepath.Join(root, "events", "archive", "node-a"))
	require.NoError(t, err)
	require.Len(t, entries, 1)
	archivePath := filepath.Join(root, "events", "archive", "node-a", entries[0].Name())

	reader, err := storage.NewJSONLStore(root, "node-b")
	require.NoError(t, err)
	state, err := reader.LoadState(context.Background())
	require.NoError(t, err)
	require.Len(t, state.Items, 2)
	index, ok := storage.ReadJournalIndex(archivePath)
	require.True(t, ok)
	require.Equal(t, uint64(2), index.MaxSequence)
	require.Zero(t, index.CorruptLines)
	archiveInfo, err := os.Stat(archivePath)
	require.NoError(t, err)
	_, matched := storage.MatchingJournalIndex(archivePath, archiveInfo)
	require.True(t, matched, "a fresh archive index must match its identity")

	skipping, err := storage.NewJSONLStore(root, "node-c")
	require.NoError(t, err)
	skippedState, err := skipping.LoadState(context.Background())
	require.NoError(t, err)
	require.Len(t, skippedState.Items, 2, "a covered archive must be replayable through the index")
	require.Zero(t, skipping.SkippedEventCount())

	events, err := skipping.Load(context.Background())
	require.NoError(t, err)
	require.Len(t, events, 2)
	require.Zero(t, skipping.SkippedEventCount(),
		"a raw journal scan must not replace the count from the last state replay")
}

// Overlapping live and archived sequence ranges must disable the index skip;
// otherwise the refused event at the duplicated sequence is never replayed.
func TestOverlappingLiveAndArchivedJournalsAreNeverSkippedTogether(t *testing.T) {
	root := t.TempDir()
	timestamp := time.Date(2026, 10, 19, 12, 0, 0, 0, time.UTC)
	archivePath := filepath.Join(root, "events", "archive", "node-a", "20260101T000000.000000000.jsonl")
	livePath := filepath.Join(root, "events", "node-a.jsonl")

	eventLine := func(id string, lamport, sequence uint64, imdbID string, eventType core.EventType, payload core.EventPayloadData) []byte {
		t.Helper()
		line, err := json.Marshal(core.Event{
			ID: id, Lamport: lamport, Sequence: sequence, Timestamp: timestamp,
			NodeID: "node-a", Type: eventType, ItemID: imdbID, Payload: payload,
		})
		require.NoError(t, err)
		return line
	}
	fullShow := func(id, title string) core.EventPayloadData {
		t.Helper()
		return core.EventPayloadData{
			core.ItemUpsertItemKey:    mustJSON(t, core.MediaItem{ID: id, Title: title, AddedAt: timestamp}),
			core.ItemUpsertPartialKey: jsontext.Value("false"),
		}
	}
	archiveLines := [][]byte{
		eventLine("archive-1", 1, 1, "tt2000001", core.EventItemUpsert, fullShow("tt2000001", "Archive One")),
		eventLine("archive-2", 2, 2, "tt2000002", core.EventItemUpsert, fullShow("tt2000002", "Archive Two")),
		eventLine("archive-3", 3, 3, "tt2000003", core.EventItemUpsert, fullShow("tt2000003", "Archive Three")),
	}
	// The live journal reuses sequence 2 for an edit of a different show.
	liveLines := [][]byte{
		eventLine("live-2", 4, 2, "tt2000001", core.EventItemUpsert, core.EventPayloadData{
			core.ItemUpsertItemKey:    jsontext.Value(`{"notes":"written while offline"}`),
			core.ItemUpsertPartialKey: jsontext.Value("true"),
		}),
	}
	writeJournalLines(t, archivePath, archiveLines)
	writeJournalLines(t, livePath, liveLines)
	require.NoError(t, storage.WriteSnapshot(root, core.Snapshot{
		SchemaVersion:    storage.SnapshotSchemaVersion,
		SnapshotID:       "overlapping-files",
		Timestamp:        timestamp.Format(time.RFC3339Nano),
		Lamport:          3,
		CompactedOffsets: map[string]uint64{"node-a": 3},
		Items: []core.MediaItem{
			{ID: "tt2000001", Title: "Archive One", AddedAt: timestamp},
			{ID: "tt2000002", Title: "Archive Two", AddedAt: timestamp},
			{ID: "tt2000003", Title: "Archive Three", AddedAt: timestamp},
		},
	}))

	store, err := storage.NewJSONLStore(root, "node-b")
	require.NoError(t, err)
	// Prime both indexes; each file then individually looks fully covered.
	_, err = store.Load(context.Background())
	require.NoError(t, err)

	state, err := store.LoadState(context.Background())
	require.NoError(t, err)
	show := state.Items["tt2000001"]
	require.NotNil(t, show.Notes, "the offline edit must not be hidden by overlapping file skips")
	require.Equal(t, "written while offline", *show.Notes)
}

func mustJSON(t *testing.T, value any) jsontext.Value {
	t.Helper()
	encoded, err := json.Marshal(value)
	require.NoError(t, err)
	return encoded
}

// indexedEventLine builds an IGNORED_ADD journal line at the given sequence.
func indexedEventLine(t *testing.T, sequence uint64, imdbID string, at time.Time) []byte {
	t.Helper()
	line, err := json.Marshal(core.Event{
		ID:        fmt.Sprintf("event-%d", sequence),
		Lamport:   sequence,
		Sequence:  sequence,
		Timestamp: at,
		NodeID:    "node-a",
		Type:      core.EventIgnoredAdd,
		ItemID:    imdbID,
		Payload:   core.EventPayloadData{},
	})
	require.NoError(t, err)
	return line
}

func writeJournalLines(t *testing.T, path string, lines [][]byte) int64 {
	t.Helper()
	var buffer bytes.Buffer
	for _, line := range lines {
		buffer.Write(line)
		buffer.WriteByte('\n')
	}
	require.NoError(t, os.MkdirAll(filepath.Dir(path), 0o755))
	require.NoError(t, os.WriteFile(path, buffer.Bytes(), 0o644))
	return int64(buffer.Len())
}

// corruptJournalPrefixPreservingStamp corrupts bytes before end while keeping
// the file size and indexed mtime unchanged.
func corruptJournalPrefixPreservingStamp(t *testing.T, path string, end int64) {
	t.Helper()
	index, ok := storage.ReadJournalIndex(path)
	require.True(t, ok, "journal index must exist before corrupting %s", path)
	data, err := os.ReadFile(path)
	require.NoError(t, err)
	require.Greater(t, int64(len(data)), end)
	for i := int64(0); i < end; i++ {
		if data[i] != '\n' {
			data[i] = 'X'
		}
	}
	require.NoError(t, os.WriteFile(path, data, 0o644))
	stamp := time.Unix(0, index.ModTimeNano)
	require.NoError(t, os.Chtimes(path, stamp, stamp))
}

// replacingJournalPreservingStamp swaps a journal's bytes while keeping its
// byte size and modification time, simulating an atomic replacement that a
// size+mtime-only cache would wrongly trust.
func replaceJournalPreservingStamp(t *testing.T, path string, lines [][]byte) {
	t.Helper()
	info, err := os.Stat(path)
	require.NoError(t, err)
	var buffer bytes.Buffer
	for _, line := range lines {
		buffer.Write(line)
		buffer.WriteByte('\n')
	}
	require.Equal(t, info.Size(), int64(buffer.Len()), "replacement must keep the journal size")
	temporary := path + ".replacement"
	require.NoError(t, os.WriteFile(temporary, buffer.Bytes(), 0o644))
	stamp := info.ModTime()
	require.NoError(t, os.Chtimes(temporary, stamp, stamp))
	require.NoError(t, os.Rename(temporary, path))
}

func TestJournalIndexRejectsSameSizeSameMtimeReplacement(t *testing.T) {
	timestamp := time.Date(2026, 10, 19, 12, 0, 0, 0, time.UTC)
	for _, archived := range []bool{false, true} {
		name := "live"
		if archived {
			name = "archive"
		}
		t.Run(name, func(t *testing.T) {
			root := t.TempDir()
			targetPath := filepath.Join(root, "events", "node-a.jsonl")
			if archived {
				targetPath = filepath.Join(root, "events", "archive", "node-a", "20260101T000000.000000000.jsonl")
			}
			oldLines := [][]byte{
				indexedEventLine(t, 1, "tt3000001", timestamp),
				indexedEventLine(t, 2, "tt3000002", timestamp),
			}
			writeJournalLines(t, targetPath, oldLines)
			require.NoError(t, storage.WriteSnapshot(root, core.Snapshot{
				SchemaVersion:    storage.SnapshotSchemaVersion,
				SnapshotID:       "replacement-" + name,
				Timestamp:        timestamp.Format(time.RFC3339Nano),
				Lamport:          2,
				CompactedOffsets: map[string]uint64{"node-a": 2},
			}))

			primed, err := storage.NewJSONLStore(root, "node-b")
			require.NoError(t, err)
			_, err = primed.Load(context.Background())
			require.NoError(t, err)
			info, err := os.Stat(targetPath)
			require.NoError(t, err)
			_, indexedBefore := storage.MatchingJournalIndex(targetPath, info)
			require.True(t, indexedBefore, "the old journal must be indexed before replacement")

			replacement := [][]byte{
				indexedEventLine(t, 1, "tt3000001", timestamp),
				indexedEventLine(t, 3, "tt3000003", timestamp),
			}
			replaceJournalPreservingStamp(t, targetPath, replacement)
			newInfo, err := os.Stat(targetPath)
			require.NoError(t, err)
			require.Equal(t, info.Size(), newInfo.Size())
			require.Equal(t, info.ModTime(), newInfo.ModTime())
			_, indexedAfter := storage.MatchingJournalIndex(targetPath, newInfo)
			require.False(t, indexedAfter, "replaced journal must not match its old index")

			indexedStore, err := storage.NewJSONLStore(root, "node-b")
			require.NoError(t, err)
			indexedState, err := indexedStore.LoadState(context.Background())
			require.NoError(t, err)
			require.Contains(t, indexedState.Ignored, "tt3000003",
				"the event above the snapshot offset must be replayed despite the stale index")

			indexPath := storage.JournalIndexPath(targetPath)
			require.NoError(t, os.Remove(indexPath))
			controlStore, err := storage.NewJSONLStore(root, "node-c")
			require.NoError(t, err)
			controlState, err := controlStore.LoadState(context.Background())
			require.NoError(t, err)
			require.Equal(t, controlState.Ignored, indexedState.Ignored,
				"indexed and unindexed loads must agree after a replacement")
		})
	}
}

func TestAppendRejectsReplacedJournalAndUsesItsMaximumSequence(t *testing.T) {
	root := t.TempDir()
	author, err := storage.NewJSONLStore(root, "node-a")
	require.NoError(t, err)
	_, err = author.Append(context.Background(), core.Event{
		Type: core.EventIgnoredAdd, ItemID: "tt5000001", Payload: core.EventPayloadData{},
	})
	require.NoError(t, err)
	journalPath := filepath.Join(root, "events", "node-a.jsonl")
	data, err := os.ReadFile(journalPath)
	require.NoError(t, err)
	var existing core.Event
	require.NoError(t, json.Unmarshal(bytes.TrimSpace(data), &existing))

	// Replace the cached journal with a same-size, same-mtime event carrying a
	// much higher sequence and a different item.
	replacement := existing
	replacement.Sequence = 5
	replacement.Lamport = 5
	replacement.ItemID = "tt5000005"
	encoded, err := json.Marshal(replacement, json.Deterministic(true))
	require.NoError(t, err)
	require.Len(t, encoded, len(bytes.TrimSpace(data)), "replacement must keep the journal size")
	replaceJournalPreservingStamp(t, journalPath, [][]byte{encoded})

	appended, err := author.Append(context.Background(), core.Event{
		Type: core.EventIgnoredAdd, ItemID: "tt5000002", Payload: core.EventPayloadData{},
	})
	require.NoError(t, err)
	require.Equal(t, uint64(6), appended.Sequence,
		"allocation must notice the replaced journal's higher maximum")

	state, err := author.LoadState(context.Background())
	require.NoError(t, err)
	require.Contains(t, state.Ignored, "tt5000005", "the cached generation must refresh the replaced journal")
	require.Contains(t, state.Ignored, "tt5000002")
}

func TestAppendRefusesExhaustedEventClocks(t *testing.T) {
	for _, tc := range []struct {
		name      string
		lamport   uint64
		sequence  uint64
		wantError string
	}{
		{name: "lamport", lamport: ^uint64(0), sequence: 1, wantError: "lamport clock exhausted"},
		{name: "sequence", lamport: 1, sequence: ^uint64(0), wantError: "sequence clock exhausted"},
	} {
		t.Run(tc.name, func(t *testing.T) {
			root := t.TempDir()
			writeJournalEventsForTest(t, root, "node-a", core.Event{
				ID: "max-clock", Lamport: tc.lamport, Sequence: tc.sequence,
				Timestamp: regressionTimestamp, NodeID: "node-a",
				Type: core.EventIgnoredAdd, ItemID: "tt9000001", Payload: core.EventPayloadData{},
			})
			store := mustStore(t, root, "node-a")
			_, err := store.LoadState(context.Background())
			require.NoError(t, err)
			journalPath := filepath.Join(root, "events", "node-a.jsonl")
			before, err := os.ReadFile(journalPath)
			require.NoError(t, err)

			_, err = store.Append(context.Background(), core.Event{
				Type: core.EventIgnoredAdd, ItemID: "tt9000002", Payload: core.EventPayloadData{},
			})
			require.ErrorContains(t, err, tc.wantError)
			after, err := os.ReadFile(journalPath)
			require.NoError(t, err)
			require.Equal(t, before, after, "an exhausted clock must not wrap and append")
		})
	}
}

func TestJournalTailStartFindsBoundary(t *testing.T) {
	oldWindow := storage.JournalTailWindow
	t.Cleanup(func() { storage.JournalTailWindow = oldWindow })

	timestamp := time.Date(2026, 10, 19, 12, 0, 0, 0, time.UTC)
	build := func(sequences []uint64) ([][]byte, []int64, int64) {
		lines := make([][]byte, 0, len(sequences))
		starts := make([]int64, len(sequences)+1)
		size := int64(0)
		for i, sequence := range sequences {
			starts[i+1] = size
			line := indexedEventLine(t, sequence, fmt.Sprintf("tt%07d", sequence), timestamp)
			lines = append(lines, line)
			size += int64(len(line)) + 1
		}
		return lines, starts, size
	}
	sequences := make([]uint64, 20)
	for i := range sequences {
		sequences[i] = uint64(i + 1)
	}
	lines, starts, size := build(sequences)
	path := filepath.Join(t.TempDir(), "journal.jsonl")
	require.Equal(t, size, writeJournalLines(t, path, lines))

	storage.JournalTailWindow = size - 1
	boundary, ok := storage.JournalTailStart(path, size, 15)
	require.True(t, ok)
	require.Equal(t, starts[16], boundary)

	// A non-monotonic journal must refuse to pick a boundary.
	swapped := make([]uint64, len(sequences))
	copy(swapped, sequences)
	swapped[9], swapped[10] = swapped[10], swapped[9]
	lines, _, size = build(swapped)
	require.Equal(t, size, writeJournalLines(t, path, lines))
	storage.JournalTailWindow = size - 1
	_, ok = storage.JournalTailStart(path, size, 5)
	require.False(t, ok)

	// A corrupt line inside the scanned range must fall back to a full scan.
	lines, _, size = build(sequences)
	lines[11] = bytes.Repeat([]byte("x"), len(lines[11]))
	require.Equal(t, size, writeJournalLines(t, path, lines))
	storage.JournalTailWindow = size - 1
	_, ok = storage.JournalTailStart(path, size, 5)
	require.False(t, ok)
}

func TestJournalIndexSkipsCoveredPrefixAndAppliesTail(t *testing.T) {
	oldWindow := storage.JournalTailWindow
	t.Cleanup(func() { storage.JournalTailWindow = oldWindow })

	root := t.TempDir()
	timestamp := time.Date(2026, 10, 19, 12, 0, 0, 0, time.UTC)
	const count = 40
	const compacted = 30
	lines := make([][]byte, 0, count)
	starts := make([]int64, count+1)
	size := int64(0)
	for i := 1; i <= count; i++ {
		starts[i] = size
		line := indexedEventLine(t, uint64(i), fmt.Sprintf("tt%07d", i), timestamp)
		lines = append(lines, line)
		size += int64(len(line)) + 1
	}
	journalPath := filepath.Join(root, "events", "node-a.jsonl")
	require.Equal(t, size, writeJournalLines(t, journalPath, lines))
	require.NoError(t, storage.WriteSnapshot(root, core.Snapshot{
		SchemaVersion:    storage.SnapshotSchemaVersion,
		SnapshotID:       "prefix-skip",
		Timestamp:        timestamp.Format(time.RFC3339Nano),
		CompactedOffsets: map[string]uint64{"node-a": compacted},
	}))

	reader, err := storage.NewJSONLStore(root, "node-b")
	require.NoError(t, err)
	state, err := reader.LoadState(context.Background())
	require.NoError(t, err)
	require.Len(t, state.Ignored, count-compacted)
	index, ok := storage.ReadJournalIndex(journalPath)
	require.True(t, ok)
	require.Equal(t, uint64(count), index.MaxSequence)
	require.True(t, index.Monotonic)
	require.Zero(t, index.CorruptLines)

	// Corrupt only the covered prefix while preserving size and mtime. The
	// replacement changes the file identity, so the stale index is rejected and
	// the malformed prefix is rescanned instead of trusted.
	corruptJournalPrefixPreservingStamp(t, journalPath, starts[21])

	// The window starts at line 25, after the damage and before covered line 30.
	storage.JournalTailWindow = size - starts[25]

	skipping, err := storage.NewJSONLStore(root, "node-c")
	require.NoError(t, err)
	skippedState, err := skipping.LoadState(context.Background())
	require.NoError(t, err)
	require.Len(t, skippedState.Ignored, count-compacted)
	require.Equal(t, uint64(20), skipping.SkippedEventCount(),
		"a same-size same-mtime corruption invalidates the indexed prefix skip")

	events, err := skipping.Load(context.Background())
	require.NoError(t, err)
	require.Len(t, events, 20, "the 20 uncorrupted lines are all readable")
	require.Equal(t, uint64(20), skipping.SkippedEventCount(),
		"raw scans must preserve the last state replay report")
	require.Equal(t, uint64(20), skipping.JournalCorruptLines)
}

// cacheJournalScan must drop a scan whose journal changed on disk meanwhile.
func TestCacheJournalScanSkipsChangedFile(t *testing.T) {
	path := filepath.Join(t.TempDir(), "journal.jsonl")
	timestamp := time.Date(2026, 10, 19, 12, 0, 0, 0, time.UTC)
	single := [][]byte{indexedEventLine(t, 1, "tt4000001", timestamp)}
	double := [][]byte{
		indexedEventLine(t, 1, "tt4000001", timestamp),
		indexedEventLine(t, 2, "tt4000002", timestamp),
	}
	writeJournalLines(t, path, single)
	before, err := os.Stat(path)
	require.NoError(t, err)

	// A concurrent append invalidates the scan that was just collected.
	writeJournalLines(t, path, double)
	storage.CacheJournalScan(path, before, storage.JournalScan{MinSequence: 1, MaxSequence: 1, Monotonic: true})
	_, ok := storage.ReadJournalIndex(path)
	require.False(t, ok, "a scan of a changed journal must not be cached")

	after, err := os.Stat(path)
	require.NoError(t, err)
	storage.CacheJournalScan(path, after, storage.JournalScan{MinSequence: 1, MaxSequence: 2, Monotonic: true})
	index, ok := storage.ReadJournalIndex(path)
	require.True(t, ok)
	require.Equal(t, after.Size(), index.Size)
	require.Equal(t, after.ModTime().UnixNano(), index.ModTimeNano)
	require.Equal(t, uint64(1), index.MinSequence)
	require.Equal(t, uint64(2), index.MaxSequence)
	require.True(t, index.Monotonic)

	matched, ok := storage.MatchingJournalIndex(path, after)
	require.True(t, ok, "a fresh index must match the journal it describes")
	require.Equal(t, index, matched)

	// Any later append must invalidate the cached metadata.
	grown := append(slices.Clone(double), indexedEventLine(t, 3, "tt4000003", timestamp))
	writeJournalLines(t, path, grown)
	grownInfo, err := os.Stat(path)
	require.NoError(t, err)
	_, ok = storage.MatchingJournalIndex(path, grownInfo)
	require.False(t, ok, "a grown journal must invalidate its index")

	// An index with inverted sequence bounds is unusable even when its stamps match.
	device, inode, ctimeNano, haveIdentity := storage.FileIdentity(grownInfo)
	require.True(t, haveIdentity)
	storage.WriteJournalIndex(path, storage.JournalIndex{
		Size:        grownInfo.Size(),
		ModTimeNano: grownInfo.ModTime().UnixNano(),
		Device:      device,
		Inode:       inode,
		CtimeNano:   ctimeNano,
		MinSequence: 5,
		MaxSequence: 4,
		Monotonic:   true,
	})
	_, ok = storage.MatchingJournalIndex(path, grownInfo)
	require.False(t, ok, "an index whose minimum sequence exceeds its maximum is invalid")
}
