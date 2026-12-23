package watchlist

import (
	"context"
	"errors"
	"sync"
	"testing"
	"time"

	"github.com/actions-bot-builder/dotfiles/watchlistd/anilist"
	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
	"github.com/stretchr/testify/require"
)

type failFirstUpsertStore struct {
	*JSONLStore
	failed bool
}

func (store *failFirstUpsertStore) Append(ctx context.Context, event Event) (Event, error) {
	if event.Type == EventItemUpsert && !store.failed {
		store.failed = true
		return Event{}, errors.New("injected first item append failure")
	}
	return store.JSONLStore.Append(ctx, event)
}

func TestFullyIgnoreRecoversPendingPatchBeforeForgettingLocalState(t *testing.T) {
	store := setupEventStoreTest(t)
	const id = "tt9800010"
	SaveItem(MediaItem{ID: id, Type: MediaTypeMovie, Title: "Purge recovery"})

	SetEventStore(&failFirstUpsertStore{JSONLStore: store})
	_, err := PatchItemWithOperationID(id, PatchItemPayload{
		Notes: new("committed before purge"), Collection: new("Shelf"),
	}, "pending-before-purge")
	require.Error(t, err)

	// The failed append remains in the WAL. Purging must first finish its shared
	// commit and local side effect, then clear that local state as the final step.
	require.True(t, FullyIgnoreItem(id))
	require.Nil(t, GetItem(id))
	store.InvalidateCache()
	require.NotContains(t, loadLocalState(store.rootDir).Items, id)

	// A later mutation also runs WAL recovery. It must not resurrect the local
	// fields from the purged operation.
	require.Error(t, SetProgress(id, SetProgressPayload{Progress: new(uint32(1))}))
	require.NotContains(t, loadLocalState(store.rootDir).Items, id)
}

func TestSetProgressRejectsZeroCompletionTimestamp(t *testing.T) {
	setupEventStoreTest(t)
	const id = "tt9800011"
	SaveItem(MediaItem{ID: id, Type: MediaTypeTV, Title: "Completion date"})
	zero := time.Time{}
	require.NoError(t, SetProgress(id, SetProgressPayload{Completed: new(true), CompletedAt: &zero}))

	item := GetItem(id)
	require.NotNil(t, item.CompletedAt)
	require.False(t, item.CompletedAt.IsZero())
	require.True(t, item.IsCompleted())
}

func TestLinkedMovieProgressDoesNotCreateTVMazeMetadata(t *testing.T) {
	store := setupEventStoreTest(t)
	const id = "tt9800012"
	SaveItem(MediaItem{ID: id, Type: MediaTypeMovie, Title: "Linked movie"})
	require.NoError(t, SaveWatchOrderRecord(store.rootDir, WatchOrderRecord{
		AniListID: 1, WatchlistID: id, Title: "Linked movie",
		Items: []WatchOrderStoredEntry{{ID: 1, TitleEnglish: "Linked movie", Format: anilist.MediaFormatMovie,
			Section: WatchOrderSectionMain}},
	}))

	response, err := (&watchlistServer{}).SetWatchOrderEntryWatched(context.Background(),
		watchlistapi.SetWatchOrderEntryWatchedRequestObject{
			Id: id, EntryId: 1, Body: &watchlistapi.SetWatchOrderEntryWatchedInput{Watched: true},
		})
	require.NoError(t, err)
	require.IsType(t, watchlistapi.SetWatchOrderEntryWatched200JSONResponse{}, response)
	tracked, err := store.HasDerivedMetadata(context.Background(), id)
	require.NoError(t, err)
	require.False(t, tracked)
}

func TestRefreshItemMetadataAfterCreateAcceptsNilContext(t *testing.T) {
	//nolint:staticcheck // nil is the regression input for this guard.
	refreshItemMetadataAfterCreate(nil, "tt_missing_context", "", false, nil)
}

func TestMemoryPieceAccountingSurvivesConcurrentLifecycleChanges(t *testing.T) {
	storage := newMemoryPieceStorage(2 * testPieceLength)
	storage.protectWindow = 0
	storage.sweepInterval = 0
	info := testTorrentInfo(8)
	openTestTorrent(t, storage, info)

	storage.mu.Lock()
	var pieces []*memoryPiece
	for _, torrentStorage := range storage.torrents {
		pieces = append(pieces, torrentStorage.pieces...)
	}
	storage.mu.Unlock()
	require.Len(t, pieces, 8)

	var workers sync.WaitGroup
	for index, piece := range pieces {
		workers.Add(3)
		go func(seed byte) {
			defer workers.Done()
			data := []byte{seed}
			for range 80 {
				_, _ = piece.WriteAt(data, 0)
				_ = piece.MarkComplete()
			}
		}(byte(index + 1))
		go func() {
			defer workers.Done()
			for range 80 {
				_ = piece.MarkNotComplete()
				piece.evict()
				piece.discard()
			}
		}()
		go func() {
			defer workers.Done()
			buffer := make([]byte, 8)
			for range 80 {
				_, _ = piece.ReadAt(buffer, 0)
				_ = piece.Completion()
			}
		}()
	}
	workers.Wait()
	storage.sweep()

	storage.mu.Lock()
	trackedBytes := int64(0)
	tracked := make(map[*memoryPiece]struct{}, len(storage.pieces))
	for piece := range storage.pieces {
		tracked[piece] = struct{}{}
		trackedBytes += piece.length
	}
	storage.mu.Unlock()
	require.GreaterOrEqual(t, storage.usedBytes(), int64(0))
	require.Equal(t, trackedBytes, storage.usedBytes())
	require.LessOrEqual(t, storage.usedBytes(), storage.budget)
	for _, piece := range pieces {
		piece.mu.RLock()
		hasData := piece.data != nil
		piece.mu.RUnlock()
		_, isTracked := tracked[piece]
		require.Equal(t, hasData, isTracked)
	}
}

func TestLockLeaseRepositoryHonorsContextWhileWaiting(t *testing.T) {
	repo := t.TempDir()
	runTestGit(t, repo, "init")
	unlock, err := lockLeaseRepository(context.Background(), repo)
	require.NoError(t, err)
	defer unlock()

	ctx, cancel := context.WithTimeout(context.Background(), 75*time.Millisecond)
	defer cancel()
	_, err = lockLeaseRepository(ctx, repo)
	require.ErrorIs(t, err, context.DeadlineExceeded)
}
