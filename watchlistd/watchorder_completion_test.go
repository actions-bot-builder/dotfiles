package watchlist

import (
	"context"
	"testing"
	"time"

	"github.com/actions-bot-builder/dotfiles/watchlistd/anilist"
	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
	"github.com/stretchr/testify/require"
)

func setProbeWatchOrderWatched(t *testing.T, entryID int64, watched bool) {
	t.Helper()
	_, err := (&watchlistServer{}).SetWatchOrderEntryWatched(context.Background(),
		watchlistapi.SetWatchOrderEntryWatchedRequestObject{
			Id: "tt992101", EntryId: entryID,
			Body: &watchlistapi.SetWatchOrderEntryWatchedInput{Watched: watched},
		})
	require.NoError(t, err)
}

func probeCompletionRecord() WatchOrderRecord {
	return WatchOrderRecord{
		AniListID: 70, WatchlistID: "tt992101", Title: "Completion Probe",
		Items: []WatchOrderStoredEntry{
			{ID: 70, TitleEnglish: "Completion Probe", Format: anilist.MediaFormatTv, StartDate: "2020-01-01", Section: WatchOrderSectionMain},
			{ID: 71, TitleEnglish: "Completion Probe Season 2", Format: anilist.MediaFormatTv, StartDate: "2022-01-01", Section: WatchOrderSectionMain},
		},
	}
}

func TestWatchOrderSeasonMarkMaintainsCompletion(t *testing.T) {
	setupEventStoreTest(t)
	ctx := context.Background()
	progress, total := uint32(1), uint32(2)
	require.True(t, AddOrUpdateItem(ctx, CreateItemPayload{
		ID: "tt992101", Type: MediaTypeTV, Title: "Completion Probe",
		Progress: &progress, TotalUnits: &total,
	}))
	require.NoError(t, SaveWatchOrderRecord(getBaseDir(), probeCompletionRecord()))

	setProbeWatchOrderWatched(t, 71, true)
	item := GetItem("tt992101")
	require.Equal(t, uint32(2), *item.Progress)
	require.NotNil(t, item.CompletedAt, "watching the last season completes the title")
	require.True(t, item.IsCompleted())

	setProbeWatchOrderWatched(t, 71, false)
	item = GetItem("tt992101")
	require.Equal(t, uint32(1), *item.Progress)
	require.Nil(t, item.CompletedAt, "un-watching the last season clears the completion mark")
	require.False(t, item.IsCompleted())
}

func TestMarkingACompletedTitleAgainPreservesItsCompletionDate(t *testing.T) {
	setupEventStoreTest(t)
	ctx := context.Background()
	progress, total := uint32(2), uint32(2)
	require.True(t, AddOrUpdateItem(ctx, CreateItemPayload{
		ID: "tt992101", Type: MediaTypeTV, Title: "Completion Probe",
		Progress: &progress, TotalUnits: &total,
	}))
	original := time.Date(2026, 2, 3, 4, 5, 6, 0, time.UTC)
	completed := true
	require.NoError(t, SetProgress("tt992101", SetProgressPayload{
		Completed: &completed, CompletedAt: &original,
	}))
	require.NoError(t, SaveWatchOrderRecord(getBaseDir(), probeCompletionRecord()))

	// Repeating the same progress completion must not move the timestamp.
	require.NoError(t, SetProgress("tt992101", SetProgressPayload{Completed: &completed}))
	item := GetItem("tt992101")
	require.Equal(t, uint32(2), *item.Progress)
	require.NotNil(t, item.CompletedAt)
	require.Equal(t, original, item.CompletedAt.UTC())
	require.True(t, item.IsCompleted())

	// Repeating a season mark at the already completed target also preserves it.
	setProbeWatchOrderWatched(t, 70, true)
	item = GetItem("tt992101")
	require.Equal(t, uint32(2), *item.Progress)
	require.NotNil(t, item.CompletedAt)
	require.Equal(t, original, item.CompletedAt.UTC())

	store, ok := currentEventStore().(*JSONLStore)
	require.True(t, ok)
	store.InvalidateCache()
	reloaded := GetItem("tt992101")
	require.NotNil(t, reloaded.CompletedAt)
	require.Equal(t, original, reloaded.CompletedAt.UTC(), "journal replay must keep the preserved timestamp")
}
