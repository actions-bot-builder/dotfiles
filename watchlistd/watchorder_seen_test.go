package watchlist

import (
	"context"
	"errors"
	"testing"

	"github.com/actions-bot-builder/dotfiles/watchlistd/anilist"
	app "github.com/actions-bot-builder/dotfiles/watchlistd/app"
	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	storage "github.com/actions-bot-builder/dotfiles/watchlistd/storage"
	watchorder "github.com/actions-bot-builder/dotfiles/watchlistd/watchorder"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
	"github.com/stretchr/testify/require"
)

func seenProbeRecord(start string) watchorder.WatchOrderRecord {
	return watchorder.WatchOrderRecord{
		AniListID: 80, WatchlistID: "tt992301", Title: "Seen Probe",
		Items: []watchorder.WatchOrderStoredEntry{
			{ID: 80, TitleEnglish: "Seen Probe", Format: anilist.MediaFormatTv, StartDate: "2020-01-01",
				Section: watchorder.WatchOrderSectionMain},
			{ID: 81, TitleEnglish: "Seen Probe Season 2", Format: anilist.MediaFormatTv, StartDate: start,
				Section: watchorder.WatchOrderSectionMain},
		},
	}
}

func TestSetWatchOrderEntryWatchedDoesNotMutateOnReadFailure(t *testing.T) {
	store := setupEventStoreTest(t)
	progress, total := uint32(1), uint32(2)
	storage.SaveItem(core.MediaItem{ID: "tt992301", Type: core.MediaTypeTV, Title: "Seen Probe",
		Progress: &progress, TotalUnits: &total})
	require.NoError(t, app.SaveWatchOrderRecord(core.GetBaseDir(), seenProbeRecord("2020-06-01")))
	core.SetEventStore(&playbackReadFailureStore{JSONLStore: store, err: errors.New("journal read failed")})

	reply, err := (&app.WatchlistServer{}).SetWatchOrderEntryWatched(context.Background(),
		watchlistapi.SetWatchOrderEntryWatchedRequestObject{
			Id: "tt992301", EntryId: int64(seenProbeEntryID),
			Body: &watchlistapi.SetWatchOrderEntryWatchedInput{Watched: true},
		})
	require.NoError(t, err)
	failure, ok := reply.(watchlistapi.SetWatchOrderEntryWatched500JSONResponse)
	require.True(t, ok, "a linked-item read failure must return 500")
	require.Equal(t, string(core.ApiErrorWatchOrderReadFailed), failure.Code)
	require.False(t, storedSeen(t), "a failed read must not fall back to the row's Seen flag")

	core.SetEventStore(store)
	storage.RefreshEventStoreFromDisk()
	require.Equal(t, uint32(1), *storage.GetItem("tt992301").Progress, "the item progress must stay unchanged")
}

func TestLinkedMarkAppendFailureKeepsSeenUntilRecovery(t *testing.T) {
	store := setupEventStoreTest(t)
	storage.SaveItem(core.MediaItem{ID: "tt992301", Type: core.MediaTypeTV, Title: "Seen Probe",
		Progress: ptr(uint32(1)), TotalUnits: ptr(uint32(2))})
	record := seenProbeRecord("2020-06-01")
	record.Items[1].Seen = true
	require.NoError(t, app.SaveWatchOrderRecord(core.GetBaseDir(), record))
	core.SetEventStore(&patchFailureStore{JSONLStore: store, appendErr: errors.New("journal unavailable")})
	reply, err := (&app.WatchlistServer{}).SetWatchOrderEntryWatched(context.Background(),
		watchlistapi.SetWatchOrderEntryWatchedRequestObject{
			Id: "tt992301", EntryId: 81,
			Body: &watchlistapi.SetWatchOrderEntryWatchedInput{Watched: true},
		})
	require.NoError(t, err)
	require.IsType(t, watchlistapi.SetWatchOrderEntryWatched500JSONResponse{}, reply)
	require.True(t, storedSeen(t))
	require.Equal(t, uint32(1), *storage.GetItem("tt992301").Progress)
	require.FileExists(t, storage.PatchWALPath())

	core.SetEventStore(store)
	storage.RefreshEventStoreFromDisk()
	require.False(t, storedSeen(t))
	require.Equal(t, uint32(2), *storage.GetItem("tt992301").Progress)
	require.NoFileExists(t, storage.PatchWALPath())
}

// seenProbeEntryID is the season row seenProbeRecord gives tt992301; it is the
// entry each seen assertion reads back.
const seenProbeEntryID uint64 = 81

func setSeenProbeWatched(t *testing.T, watched bool) {
	t.Helper()
	_, err := (&app.WatchlistServer{}).SetWatchOrderEntryWatched(context.Background(),
		watchlistapi.SetWatchOrderEntryWatchedRequestObject{
			Id: "tt992301", EntryId: int64(seenProbeEntryID),
			Body: &watchlistapi.SetWatchOrderEntryWatchedInput{Watched: watched},
		})
	require.NoError(t, err)
}

func storedSeen(t *testing.T) bool {
	t.Helper()
	record, _, found := watchorder.FindWatchOrderRecord(LoadWatchOrdersOrFail(t, core.GetBaseDir()), "tt992301", 0, "")
	require.True(t, found)
	for _, entry := range record.Items {
		if uint64(entry.ID) == seenProbeEntryID {
			return entry.Seen
		}
	}
	require.FailNowf(t, "missing entry", "record has no entry %d", seenProbeEntryID)
	return false
}

func TestSeasonMarkDoesNotSetSeenOnALinkedRow(t *testing.T) {
	setupEventStoreTest(t)
	progress, total := uint32(1), uint32(2)
	require.True(t, storage.AddOrUpdateItem(context.Background(), core.CreateItemPayload{
		ID: "tt992301", Type: core.MediaTypeTV, Title: "Seen Probe",
		Progress: &progress, TotalUnits: &total,
	}))
	require.NoError(t, app.SaveWatchOrderRecord(core.GetBaseDir(), seenProbeRecord("2020-06-01")))

	setSeenProbeWatched(t, true)
	require.False(t, storedSeen(t), "progress already says the row is watched")
	require.Equal(t, uint32(2), *storage.GetItem("tt992301").Progress)

	setSeenProbeWatched(t, false)
	require.False(t, storedSeen(t))
	require.Equal(t, uint32(1), *storage.GetItem("tt992301").Progress)
}

func TestSeasonMarkClearsAStaleSeenFlag(t *testing.T) {
	setupEventStoreTest(t)
	progress, total := uint32(1), uint32(2)
	require.True(t, storage.AddOrUpdateItem(context.Background(), core.CreateItemPayload{
		ID: "tt992301", Type: core.MediaTypeTV, Title: "Seen Probe",
		Progress: &progress, TotalUnits: &total,
	}))
	record := seenProbeRecord("2020-06-01")
	record.Items[1].Seen = true
	require.NoError(t, app.SaveWatchOrderRecord(core.GetBaseDir(), record))

	setSeenProbeWatched(t, true)
	require.False(t, storedSeen(t))
}

func TestUnlinkedAndUnairedRowsKeepTheirSeenMark(t *testing.T) {
	setupEventStoreTest(t)
	progress, total := uint32(1), uint32(2)
	require.True(t, storage.AddOrUpdateItem(context.Background(), core.CreateItemPayload{
		ID: "tt992301", Type: core.MediaTypeTV, Title: "Seen Probe",
		Progress: &progress, TotalUnits: &total,
	}))
	require.NoError(t, app.SaveWatchOrderRecord(core.GetBaseDir(), seenProbeRecord("2099-01-01")))

	setSeenProbeWatched(t, true)
	require.True(t, storedSeen(t))
	require.Equal(t, uint32(1), *storage.GetItem("tt992301").Progress)
}
