package watchlist

import (
	"strings"
	"testing"
	"time"

	"github.com/actions-bot-builder/dotfiles/watchlistd/anilist"
	"github.com/actions-bot-builder/dotfiles/watchlistd/api"
	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	watchorder "github.com/actions-bot-builder/dotfiles/watchlistd/watchorder"
	"github.com/samber/lo"
	"github.com/stretchr/testify/require"
)

func enrichedRows(t *testing.T, record watchorder.WatchOrderRecord, orders map[string]watchorder.WatchOrderRecord,
	media []core.MediaItem) *[]api.WatchOrderStoredEntry {
	t.Helper()
	return watchorder.EnrichWatchOrderView(watchorder.ApiWatchOrderRecordWithMedia(record, media), record, orders, media).Items
}

func syntheticPlayedAnime() ([]core.MediaItem, map[string]watchorder.WatchOrderRecord) {
	watchedAt := time.Date(2026, 1, 2, 10, 0, 0, 0, time.UTC)
	items := []core.MediaItem{
		{
			ID: "test:series-a", Type: core.MediaTypeTV, Title: "Example Series",
			LastWatchedAt: &watchedAt, LastWatchedPath: new("/media/example/episode-01.mkv"),
		},
		{ID: "test:series-b", Type: core.MediaTypeTV, Title: "Another Example"},
	}
	seriesA := watchorder.WatchOrderRecord{
		AniListID: 7001, WatchlistID: "test:series-a", Title: "Example Series",
		Items: []watchorder.WatchOrderStoredEntry{
			syntheticPlayedSeasonEntry(701, "Example Series Season 1", "2020-01-01"),
			syntheticPlayedSeasonEntry(702, "Example Series Season 2", "2021-01-01"),
			syntheticPlayedSeasonEntry(703, "Example Series Season 3", "2022-01-01"),
		},
	}
	seriesB := watchorder.WatchOrderRecord{
		AniListID: 7002, WatchlistID: "test:series-b", Title: "Another Example",
		Items: []watchorder.WatchOrderStoredEntry{
			syntheticPlayedSeasonEntry(704, "Another Example Season 1", "2020-01-01"),
		},
	}
	orders := map[string]watchorder.WatchOrderRecord{
		watchorder.RecordKey(seriesA): seriesA,
		watchorder.RecordKey(seriesB): seriesB,
	}
	return items, orders
}

func syntheticPlayedSeasonEntry(id uint64, title, startDate string) watchorder.WatchOrderStoredEntry {
	return watchorder.WatchOrderStoredEntry{
		ID: watchorder.FlexUint64(id), TitleEnglish: title, TitleRomaji: title,
		Format: anilist.MediaFormatTv, Status: anilist.MediaStatusFinished,
		StartDate: startDate, Section: watchorder.WatchOrderSectionMain,
	}
}

func syntheticPlayedItem(t *testing.T, items []core.MediaItem, id string) core.MediaItem {
	t.Helper()
	for _, item := range items {
		if item.ID == id {
			return item
		}
	}
	require.FailNowf(t, "missing synthetic item", "no item %s", id)
	return core.MediaItem{}
}

func apiRow(t *testing.T, record watchorder.WatchOrderRecord, orders map[string]watchorder.WatchOrderRecord,
	items []core.MediaItem, id uint64) *apiRowView {
	t.Helper()
	for _, row := range *enrichedRows(t, record, orders, items) {
		if uint64(row.Id) == id {
			return &apiRowView{
				season: lo.FromPtr(row.Season), missing: *row.MissingEarlier,
				linked: lo.FromPtr(row.LinkedWatchlistId), state: lo.FromPtr(row.StatusState),
			}
		}
	}
	require.FailNowf(t, "missing synthetic row", "record %q has no row %d", record.Title, id)
	return nil
}

type apiRowView struct {
	season  int
	missing []string
	linked  string
	state   api.WatchOrderStoredEntryStatusState
}

func TestSyntheticFirstSeasonHasNoPredecessorWarning(t *testing.T) {
	items, orders := syntheticPlayedAnime()
	item := syntheticPlayedItem(t, items, "test:series-a")
	record := orders[item.ID]

	first := apiRow(t, record, orders, items, 701)
	require.Equal(t, 1, first.season)
	require.Empty(t, first.missing)

	late := apiRow(t, record, orders, items, 703)
	require.Equal(t, 3, late.season)
	require.Equal(t, "test:series-a", late.linked)
	require.NotEmpty(t, late.missing)
}

func TestSyntheticUnplayedFirstSeasonHasNoPredecessorWarning(t *testing.T) {
	items, orders := syntheticPlayedAnime()
	item := syntheticPlayedItem(t, items, "test:series-b")
	record := orders[item.ID]

	first := apiRow(t, record, orders, items, 704)
	require.Equal(t, 1, first.season)
	require.Empty(t, first.missing)
}

func TestSyntheticPlaybackMarksOnlyItsFirstSeasonWatching(t *testing.T) {
	items, orders := syntheticPlayedAnime()
	item := syntheticPlayedItem(t, items, "test:series-a")
	record := orders[item.ID]

	for _, row := range *enrichedRows(t, record, orders, items) {
		if row.Season == nil {
			continue
		}
		switch *row.Season {
		case 1:
			require.Equal(t, api.WatchOrderStoredEntryStatusStateInProgress,
				lo.FromPtr(row.StatusState), "the watched first season")
		case 2, 3:
			require.Equal(t, api.WatchOrderStoredEntryStatusStateNotStarted,
				lo.FromPtr(row.StatusState), "later season %d", *row.Season)
		}
	}
}

func TestSyntheticPlayedItemsDoNotMarkLaterSeasonsWatching(t *testing.T) {
	items, orders := syntheticPlayedAnime()
	checked := 0
	for _, item := range items {
		record, found := orders[item.ID]
		require.Truef(t, found, "no watch order for synthetic item %s", item.ID)
		for _, row := range *enrichedRows(t, record, orders, items) {
			if row.Season == nil || *row.Season <= 1 || row.LinkedWatchlistId == nil ||
				!strings.EqualFold(*row.LinkedWatchlistId, item.ID) {
				continue
			}
			checked++
			require.NotEqualf(t, api.WatchOrderStoredEntryStatusStateInProgress,
				lo.FromPtr(row.StatusState), "%s: season %d has no item of its own",
				item.ID, *row.Season)
		}
	}
	require.NotZero(t, checked, "no later season stays linked to its parent item")
}

func TestSyntheticItemsHaveNoFalseFirstSeasonWarning(t *testing.T) {
	items, orders := syntheticPlayedAnime()
	checked := 0
	for _, item := range items {
		record, found := orders[item.ID]
		require.Truef(t, found, "no watch order for synthetic item %s", item.ID)
		for _, row := range *enrichedRows(t, record, orders, items) {
			if row.Season == nil || *row.Season != 1 || row.LinkedWatchlistId == nil ||
				!strings.EqualFold(*row.LinkedWatchlistId, item.ID) {
				continue
			}
			checked++
			require.Emptyf(t, row.MissingEarlier,
				"%s would warn before playing", item.ID)
		}
	}
	require.NotZero(t, checked, "no first season remained linked to its parent")
}
