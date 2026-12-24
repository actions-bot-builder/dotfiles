package watchlist

import (
	"context"
	"fmt"
	"os"
	"path/filepath"
	"strings"
	"sync"
	"testing"

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	storage "github.com/actions-bot-builder/dotfiles/watchlistd/storage"
	"github.com/stretchr/testify/require"
)

// A crash-truncated fragment must not absorb the next appended event.
func TestAppendSeparatesTornJournalLine(t *testing.T) {
	root := t.TempDir()
	writeRawJournal(t, root, "node-a", `{"torn":`)

	store := mustStore(t, root, "node-a")
	_, err := store.Append(context.Background(), core.Event{
		Type: core.EventIgnoredAdd, ItemID: "tt1234567", Payload: core.EventPayloadData{},
	})
	require.NoError(t, err)

	data, err := os.ReadFile(filepath.Join(root, "events", "node-a.jsonl"))
	require.NoError(t, err)
	require.Contains(t, string(data), "{\"torn\":\n", "torn fragment must stay isolated on its own line")
	_, ignored := loadState(t, store).Ignored["tt1234567"]
	require.True(t, ignored, "the complete event after a torn fragment must still apply")
}

func TestAppendSeparatesNULTerminatedJournalLine(t *testing.T) {
	root := t.TempDir()
	writeRawJournal(t, root, "node-a", "{\x00")
	store := mustStore(t, root, "node-a")
	_, err := store.Append(context.Background(), core.Event{Type: core.EventIgnoredAdd, ItemID: "tt1234567", Payload: core.EventPayloadData{}})
	require.NoError(t, err)
	_, ignored := loadState(t, mustStore(t, root, "node-a")).Ignored["tt1234567"]
	require.True(t, ignored)
}

// Journals must never be rewritten; torn fragments stay isolated.
func TestCompactionNeverRewritesJournalBytes(t *testing.T) {
	root := t.TempDir()
	encoded := mustJSON(t, core.Event{
		ID: "survivor", Lamport: 1, Sequence: 1, Timestamp: regressionTimestamp,
		NodeID: "node-b", Type: core.EventItemUpsert, ItemID: "tt1234567",
		Payload: upsertPayload(t, core.MediaItem{ID: "tt1234567", Title: "Intact", AddedAt: regressionTimestamp}),
	})
	contents := string(encoded) + "\n{this line is corrupt\nfragment-without-newline"
	journalPath := filepath.Join(root, "events", "node-b.jsonl")
	writeRawJournal(t, root, "node-b", contents)

	store := mustStore(t, root, "node-b")
	require.Equal(t, "Intact", loadState(t, store).Items["tt1234567"].Title)
	compacted, err := store.Compact(context.Background(), true, 1)
	require.NoError(t, err)
	require.True(t, compacted)

	afterCompaction, err := os.ReadFile(journalPath)
	require.NoError(t, err)
	require.Equal(t, contents, string(afterCompaction), "compaction must never rewrite journal bytes")

	_, err = store.Append(context.Background(), core.Event{
		Type: core.EventIgnoredAdd, ItemID: "tt7654321", Payload: core.EventPayloadData{},
	})
	require.NoError(t, err)
	afterAppend, err := os.ReadFile(journalPath)
	require.NoError(t, err)
	require.True(t, strings.HasPrefix(string(afterAppend), contents+"\n"),
		"appended event must be separated from the torn fragment, got %q", afterAppend)
	lines := strings.Split(strings.TrimSuffix(string(afterAppend), "\n"), "\n")
	require.Equal(t, "fragment-without-newline", lines[len(lines)-2], "torn fragment must stay on its own line")
}

func TestConcurrentStoresSameNodeKeepUniqueSequences(t *testing.T) {
	root := t.TempDir()
	stores := []*storage.JSONLStore{mustStore(t, root, "same-node"), mustStore(t, root, "same-node")}

	const perStore = 20
	results := make(chan core.Event, perStore*2)
	errors := make(chan error, perStore*2)
	var wg sync.WaitGroup
	for storeIndex, store := range stores {
		for index := range perStore {
			wg.Add(1)
			go func(store *storage.JSONLStore, storeIndex, index int) {
				defer wg.Done()
				event, appendErr := store.Append(context.Background(), core.Event{
					Type:    core.EventIgnoredAdd,
					ItemID:  fmt.Sprintf("tt%07d", 1000000+storeIndex*perStore+index),
					Payload: core.EventPayloadData{},
				})
				if appendErr != nil {
					errors <- appendErr
					return
				}
				results <- event
			}(store, storeIndex, index)
		}
	}
	wg.Wait()
	close(results)
	close(errors)
	for appendErr := range errors {
		require.NoError(t, appendErr)
	}
	sequences := make(map[uint64]struct{}, perStore*2)
	for event := range results {
		_, duplicate := sequences[event.Sequence]
		require.False(t, duplicate, "sequence %d was reused", event.Sequence)
		sequences[event.Sequence] = struct{}{}
	}
	require.Len(t, sequences, perStore*2)
}

func TestConcurrentAppendAndCompactionPreservesEvents(t *testing.T) {
	root := t.TempDir()
	store := mustStore(t, root, "node-a")

	const count = 40
	start := make(chan struct{})
	stopCompaction := make(chan struct{})
	compactionDone := make(chan struct{})
	ready := sync.WaitGroup{}
	ready.Add(count + 1)
	go func() {
		defer close(compactionDone)
		ready.Done()
		<-start
		for {
			select {
			case <-stopCompaction:
				return
			default:
				if _, compactErr := store.Compact(context.Background(), true, 1); compactErr != nil {
					t.Errorf("compaction failed: %v", compactErr)
					return
				}
			}
		}
	}()

	var wg sync.WaitGroup
	errors := make(chan error, count)
	for index := range count {
		wg.Add(1)
		go func(index int) {
			defer wg.Done()
			ready.Done()
			<-start
			if _, appendErr := store.Append(context.Background(), core.Event{
				Type:    core.EventIgnoredAdd,
				ItemID:  fmt.Sprintf("tt%07d", 2000000+index),
				Payload: core.EventPayloadData{},
			}); appendErr != nil {
				errors <- appendErr
			}
		}(index)
	}
	ready.Wait()
	close(start)
	wg.Wait()
	close(stopCompaction)
	<-compactionDone
	close(errors)
	for appendErr := range errors {
		require.NoError(t, appendErr)
	}

	store.InvalidateCache()
	state := loadState(t, store)
	for index := range count {
		id := fmt.Sprintf("tt%07d", 2000000+index)
		_, exists := state.Ignored[id]
		require.True(t, exists, "event for %s was lost during concurrent compaction", id)
	}
}
