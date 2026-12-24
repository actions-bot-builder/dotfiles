package watchlist

import (
	"context"
	"errors"
	"sync"
	"testing"
	"time"

	"github.com/actions-bot-builder/dotfiles/watchlistd/anilist"
	app "github.com/actions-bot-builder/dotfiles/watchlistd/app"
	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	storagepkg "github.com/actions-bot-builder/dotfiles/watchlistd/storage"
	streaming "github.com/actions-bot-builder/dotfiles/watchlistd/streaming"
	watchorder "github.com/actions-bot-builder/dotfiles/watchlistd/watchorder"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
	"github.com/stretchr/testify/require"
)

type failFirstUpsertStore struct {
	*storagepkg.JSONLStore
	failed bool
}

func (store *failFirstUpsertStore) Append(ctx context.Context, event core.Event) (core.Event, error) {
	if event.Type == core.EventItemUpsert && !store.failed {
		store.failed = true
		return core.Event{}, errors.New("injected first item append failure")
	}
	return store.JSONLStore.Append(ctx, event)
}

func TestFullyIgnoreRecoversPendingPatchBeforeForgettingLocalState(t *testing.T) {
	store := setupEventStoreTest(t)
	const id = "tt9800010"
	storagepkg.SaveItem(core.MediaItem{ID: id, Type: core.MediaTypeMovie, Title: "Purge recovery"})

	core.SetEventStore(&failFirstUpsertStore{JSONLStore: store})
	_, err := storagepkg.PatchItemWithOperationID(id, core.PatchItemPayload{
		Notes: new("committed before purge"), Collection: new("Shelf"),
	}, "pending-before-purge")
	require.Error(t, err)

	// The failed append remains in the WAL. Purging must first finish its shared
	// commit and local side effect, then clear that local state as the final step.
	require.True(t, storagepkg.FullyIgnoreItem(id))
	require.Nil(t, storagepkg.GetItem(id))
	store.InvalidateCache()
	require.NotContains(t, storagepkg.LoadLocalState(store.RootDir).Items, id)

	// A later mutation also runs WAL recovery. It must not resurrect the local
	// fields from the purged operation.
	require.Error(t, storagepkg.SetProgress(id, core.SetProgressPayload{Progress: new(uint32(1))}))
	require.NotContains(t, storagepkg.LoadLocalState(store.RootDir).Items, id)
}

func TestSetProgressRejectsZeroCompletionTimestamp(t *testing.T) {
	setupEventStoreTest(t)
	const id = "tt9800011"
	storagepkg.SaveItem(core.MediaItem{ID: id, Type: core.MediaTypeTV, Title: "Completion date"})
	zero := time.Time{}
	require.NoError(t, storagepkg.SetProgress(id, core.SetProgressPayload{Completed: new(true), CompletedAt: &zero}))

	item := storagepkg.GetItem(id)
	require.NotNil(t, item.CompletedAt)
	require.False(t, item.CompletedAt.IsZero())
	require.True(t, item.IsCompleted())
}

func TestLinkedMovieProgressDoesNotCreateTVMazeMetadata(t *testing.T) {
	store := setupEventStoreTest(t)
	const id = "tt9800012"
	storagepkg.SaveItem(core.MediaItem{ID: id, Type: core.MediaTypeMovie, Title: "Linked movie"})
	require.NoError(t, app.SaveWatchOrderRecord(store.RootDir, watchorder.WatchOrderRecord{
		AniListID: 1, WatchlistID: id, Title: "Linked movie",
		Items: []watchorder.WatchOrderStoredEntry{{ID: 1, TitleEnglish: "Linked movie", Format: anilist.MediaFormatMovie,
			Section: watchorder.WatchOrderSectionMain}},
	}))

	response, err := (&app.WatchlistServer{}).SetWatchOrderEntryWatched(context.Background(),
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
	app.RefreshItemMetadataAfterCreate(nil, "tt_missing_context", "", false, nil)
}

func TestMemoryPieceAccountingSurvivesConcurrentLifecycleChanges(t *testing.T) {
	storage := streaming.NewMemoryPieceStorage(2 * testPieceLength)
	storage.ProtectWindow = 0
	storage.SweepInterval = 0
	info := testTorrentInfo(8)
	openTestTorrent(t, storage, info)

	storage.Mu.Lock()
	var pieces []*streaming.MemoryPiece
	for _, torrentStorage := range storage.Torrents {
		pieces = append(pieces, torrentStorage.Pieces...)
	}
	storage.Mu.Unlock()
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
				piece.Evict()
				piece.Discard()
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
	storage.Sweep()

	storage.Mu.Lock()
	trackedBytes := int64(0)
	tracked := make(map[*streaming.MemoryPiece]struct{}, len(storage.Pieces))
	for piece := range storage.Pieces {
		tracked[piece] = struct{}{}
		trackedBytes += piece.Length
	}
	storage.Mu.Unlock()
	require.GreaterOrEqual(t, storage.UsedBytes(), int64(0))
	require.Equal(t, trackedBytes, storage.UsedBytes())
	require.LessOrEqual(t, storage.UsedBytes(), storage.Budget)
	for _, piece := range pieces {
		piece.Mu.RLock()
		hasData := piece.Data != nil
		piece.Mu.RUnlock()
		_, isTracked := tracked[piece]
		require.Equal(t, hasData, isTracked)
	}
}

func TestLockLeaseRepositoryHonorsContextWhileWaiting(t *testing.T) {
	repo := t.TempDir()
	runTestGit(t, repo, "init")
	unlock, err := core.LockLeaseRepository(context.Background(), repo)
	require.NoError(t, err)
	defer unlock()

	ctx, cancel := context.WithTimeout(context.Background(), 75*time.Millisecond)
	defer cancel()
	_, err = core.LockLeaseRepository(ctx, repo)
	require.ErrorIs(t, err, context.DeadlineExceeded)
}
