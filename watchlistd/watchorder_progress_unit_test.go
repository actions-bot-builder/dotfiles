package watchlist

import (
	"context"
	"testing"

	"github.com/actions-bot-builder/dotfiles/watchlistd/anilist"
	app "github.com/actions-bot-builder/dotfiles/watchlistd/app"
	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	storage "github.com/actions-bot-builder/dotfiles/watchlistd/storage"
	watchorder "github.com/actions-bot-builder/dotfiles/watchlistd/watchorder"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
	"github.com/stretchr/testify/require"
)

func TestSplitCourBatchUsesItsOwnProgressUnit(t *testing.T) {
	setupEventStoreTest(t)
	ctx := context.Background()
	progress, total := uint32(3), uint32(3)
	require.True(t, storage.AddOrUpdateItem(ctx, core.CreateItemPayload{
		ID: "tt992001", Type: core.MediaTypeTV, Title: "Split Cour",
		Progress: &progress, TotalUnits: &total,
	}))
	record := watchorder.WatchOrderRecord{
		AniListID: 60, WatchlistID: "tt992001", Title: "Split Cour",
		Items: []watchorder.WatchOrderStoredEntry{
			{ID: 60, TitleEnglish: "Split Cour", Format: anilist.MediaFormatTv, StartDate: "2020-01-01", Section: watchorder.WatchOrderSectionMain},
			{ID: 61, TitleEnglish: "Split Cour Season 2", Format: anilist.MediaFormatTv, StartDate: "2022-01-01", Section: watchorder.WatchOrderSectionMain},
			{ID: 62, TitleEnglish: "Split Cour Season 3", Format: anilist.MediaFormatTv, StartDate: "2024-01-01", Section: watchorder.WatchOrderSectionMain},
			{ID: 63, TitleEnglish: "Split Cour Season 3 Part 2", Format: anilist.MediaFormatTv, StartDate: "2024-04-01", Section: watchorder.WatchOrderSectionMain},
		},
	}
	require.NoError(t, app.SaveWatchOrderRecord(core.GetBaseDir(), record))

	seasons := watchorder.BuildWatchOrderSeasons(record)
	require.Equal(t, 3, seasons.Count)
	require.Equal(t, 4, seasons.AiredUnits())
	require.Equal(t, 3, seasons.NumberByEntry[62], "both batches stay season 3")
	require.Equal(t, 3, seasons.NumberByEntry[63])
	require.Equal(t, 3, seasons.UnitByEntry[62])
	require.Equal(t, 4, seasons.UnitByEntry[63], "Part 2 is the next progress unit")

	view := watchorder.ApiWatchOrderView(record)
	statusByID := map[int64]string{}
	seasonByID := map[int64]int{}
	for _, entry := range *view.Items {
		statusByID[entry.Id] = string(*entry.StatusState)
		seasonByID[entry.Id] = *entry.Season
	}
	require.Equal(t, string(watchlistapi.WatchOrderStoredEntryStatusStateWatched), statusByID[62])
	require.Equal(t, string(watchlistapi.WatchOrderStoredEntryStatusStateInProgress), statusByID[63], "Part 2 is the next unit, not watched")
	require.Equal(t, 3, seasonByID[62])
	require.Equal(t, 3, seasonByID[63], "the API reports the season, not the progress unit")

	watched := true
	_, err := (&app.WatchlistServer{}).SetWatchOrderEntryWatched(ctx, watchlistapi.SetWatchOrderEntryWatchedRequestObject{
		Id: "tt992001", EntryId: 63, Body: &watchlistapi.SetWatchOrderEntryWatchedInput{Watched: watched},
	})
	require.NoError(t, err)
	require.Equal(t, uint32(4), *storage.GetItem("tt992001").Progress,
		"marking Part 2 watched advances to its own unit")

	unwatched := false
	_, err = (&app.WatchlistServer{}).SetWatchOrderEntryWatched(ctx, watchlistapi.SetWatchOrderEntryWatchedRequestObject{
		Id: "tt992001", EntryId: 63, Body: &watchlistapi.SetWatchOrderEntryWatchedInput{Watched: unwatched},
	})
	require.NoError(t, err)
	require.Equal(t, uint32(3), *storage.GetItem("tt992001").Progress)
}
