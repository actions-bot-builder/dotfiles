package watchlist

import (
	"context"
	"testing"
	"time"

	"github.com/actions-bot-builder/dotfiles/watchlistd/anilist"
	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	playback "github.com/actions-bot-builder/dotfiles/watchlistd/media/playback"
	storage "github.com/actions-bot-builder/dotfiles/watchlistd/storage"
	watchorder "github.com/actions-bot-builder/dotfiles/watchlistd/watchorder"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
	"github.com/stretchr/testify/require"
)

func markTorrentPlayed(t *testing.T, baseDir, id string) {
	t.Helper()
	ids, err := playback.RecordPlaybackReport(context.Background(), baseDir, playback.PlaybackReport{
		Path:     "http://127.0.0.1:8090/stream/S01E01.mkv",
		Position: 120, Event: playback.PlaybackEventStop, PlayedAt: time.Now().UTC().Add(-time.Hour),
		ItemID: id,
	})
	require.NoError(t, err)
	require.Equal(t, []string{id}, ids)
}

func rowStatus(t *testing.T, record watchorder.WatchOrderRecord) string {
	t.Helper()
	view := watchorder.ApiWatchOrderView(record)
	require.NotEmpty(t, *view.Items)
	return string(*(*view.Items)[0].StatusState)
}

func TestRowStatusDoesNotBorrowProgressAcrossMediaKinds(t *testing.T) {
	setupEventStoreTest(t)
	total := uint32(15)
	storage.SaveItem(core.MediaItem{ID: "tt770010", Type: core.MediaTypeTV, Title: "Adaptation", TotalUnits: &total})
	markTorrentPlayed(t, core.GetBaseDir(), "tt770010")

	view := watchorder.ApiWatchOrderView(watchorder.WatchOrderRecord{
		WatchlistID: "tt770010", Title: "Adaptation",
		Items: []watchorder.WatchOrderStoredEntry{
			{ID: 701, TitleEnglish: "Adaptation", Format: anilist.MediaFormatTv, StartDate: "2020-01-01", Section: watchorder.WatchOrderSectionMain},
			{ID: 702, TitleEnglish: "Adaptation", Format: anilist.MediaFormatManga, StartDate: "2020-01-01", Section: watchorder.WatchOrderSectionReading, LinkedWatchlistID: "tt770010"},
		},
	})
	rows := *view.Items
	require.Equal(t, string(watchlistapi.WatchOrderStoredEntryStatusStateInProgress), string(*rows[0].StatusState))
	require.Equal(t, string(watchlistapi.WatchOrderStoredEntryStatusStateNotStarted), string(*rows[1].StatusState),
		"episode playback is not chapter progress")

	chapters := uint32(40)
	storage.SaveItem(core.MediaItem{ID: "al:manga:770011", Type: core.MediaTypeManga, Title: "Source Manga", Progress: &chapters})
	mirror := watchorder.ApiWatchOrderView(watchorder.WatchOrderRecord{
		WatchlistID: "al:manga:770011", Title: "Source Manga",
		Items: []watchorder.WatchOrderStoredEntry{
			{ID: 711, TitleEnglish: "Source Manga", Format: anilist.MediaFormatManga, StartDate: "2020-01-01", Section: watchorder.WatchOrderSectionReading, LinkedWatchlistID: "al:manga:770011"},
			{ID: 712, TitleEnglish: "Source Manga", Format: anilist.MediaFormatTv, StartDate: "2020-01-01", Section: watchorder.WatchOrderSectionMain, LinkedWatchlistID: "al:manga:770011"},
		},
	})
	mirrorRows := *mirror.Items
	require.Equal(t, string(watchlistapi.WatchOrderStoredEntryStatusStateInProgress), string(*mirrorRows[0].StatusState))
	require.Equal(t, string(watchlistapi.WatchOrderStoredEntryStatusStateNotStarted), string(*mirrorRows[1].StatusState),
		"chapter progress is not watched seasons")
}

func TestTorrentPlaybackCountsAsWatchingInWatchOrderRows(t *testing.T) {
	setupEventStoreTest(t)
	baseDir := core.GetBaseDir()
	storage.SaveItem(core.MediaItem{ID: "tt992401", Type: core.MediaTypeTV, Title: "Torrent Show"})
	storage.SaveItem(core.MediaItem{ID: "tt992402", Type: core.MediaTypeMovie, Title: "Torrent Movie"})
	markTorrentPlayed(t, baseDir, "tt992401")
	markTorrentPlayed(t, baseDir, "tt992402")

	require.Equal(t, string(watchlistapi.WatchOrderStoredEntryStatusStateInProgress), rowStatus(t, watchorder.WatchOrderRecord{
		AniListID: 90, WatchlistID: "tt992401", Title: "Torrent Show",
		Items: []watchorder.WatchOrderStoredEntry{
			{ID: 90, TitleEnglish: "Torrent Show", Format: anilist.MediaFormatTv, StartDate: "2020-01-01", Section: watchorder.WatchOrderSectionMain},
		},
	}))
	require.Equal(t, string(watchlistapi.WatchOrderStoredEntryStatusStateInProgress), rowStatus(t, watchorder.WatchOrderRecord{
		WatchlistID: "tt992402", Title: "Torrent Movie",
		Items: []watchorder.WatchOrderStoredEntry{
			{ID: 91, TitleEnglish: "Torrent Movie", Format: anilist.MediaFormatMovie, StartDate: "2020-01-01", Section: watchorder.WatchOrderSectionMain},
		},
	}))
}
