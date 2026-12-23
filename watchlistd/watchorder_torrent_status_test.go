package watchlist

import (
	"context"
	"testing"
	"time"

	"github.com/actions-bot-builder/dotfiles/watchlistd/anilist"
	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
	"github.com/stretchr/testify/require"
)

func markTorrentPlayed(t *testing.T, baseDir, id string) {
	t.Helper()
	ids, err := RecordPlaybackReport(context.Background(), baseDir, PlaybackReport{
		Path:     "http://127.0.0.1:8090/stream/S01E01.mkv",
		Position: 120, Event: playbackEventStop, PlayedAt: time.Now().UTC().Add(-time.Hour),
		ItemID: id,
	})
	require.NoError(t, err)
	require.Equal(t, []string{id}, ids)
}

func rowStatus(t *testing.T, record WatchOrderRecord) string {
	t.Helper()
	view := apiWatchOrderView(record)
	require.NotEmpty(t, *view.Items)
	return string(*(*view.Items)[0].StatusState)
}

func TestRowStatusDoesNotBorrowProgressAcrossMediaKinds(t *testing.T) {
	setupEventStoreTest(t)
	total := uint32(15)
	SaveItem(MediaItem{ID: "tt770010", Type: MediaTypeTV, Title: "Adaptation", TotalUnits: &total})
	markTorrentPlayed(t, getBaseDir(), "tt770010")

	view := apiWatchOrderView(WatchOrderRecord{
		WatchlistID: "tt770010", Title: "Adaptation",
		Items: []WatchOrderStoredEntry{
			{ID: 701, TitleEnglish: "Adaptation", Format: anilist.MediaFormatTv, StartDate: "2020-01-01", Section: WatchOrderSectionMain},
			{ID: 702, TitleEnglish: "Adaptation", Format: anilist.MediaFormatManga, StartDate: "2020-01-01", Section: WatchOrderSectionReading, LinkedWatchlistID: "tt770010"},
		},
	})
	rows := *view.Items
	require.Equal(t, string(watchlistapi.WatchOrderStoredEntryStatusStateInProgress), string(*rows[0].StatusState))
	require.Equal(t, string(watchlistapi.WatchOrderStoredEntryStatusStateNotStarted), string(*rows[1].StatusState),
		"episode playback is not chapter progress")

	chapters := uint32(40)
	SaveItem(MediaItem{ID: "al:manga:770011", Type: MediaTypeManga, Title: "Source Manga", Progress: &chapters})
	mirror := apiWatchOrderView(WatchOrderRecord{
		WatchlistID: "al:manga:770011", Title: "Source Manga",
		Items: []WatchOrderStoredEntry{
			{ID: 711, TitleEnglish: "Source Manga", Format: anilist.MediaFormatManga, StartDate: "2020-01-01", Section: WatchOrderSectionReading, LinkedWatchlistID: "al:manga:770011"},
			{ID: 712, TitleEnglish: "Source Manga", Format: anilist.MediaFormatTv, StartDate: "2020-01-01", Section: WatchOrderSectionMain, LinkedWatchlistID: "al:manga:770011"},
		},
	})
	mirrorRows := *mirror.Items
	require.Equal(t, string(watchlistapi.WatchOrderStoredEntryStatusStateInProgress), string(*mirrorRows[0].StatusState))
	require.Equal(t, string(watchlistapi.WatchOrderStoredEntryStatusStateNotStarted), string(*mirrorRows[1].StatusState),
		"chapter progress is not watched seasons")
}

func TestTorrentPlaybackCountsAsWatchingInWatchOrderRows(t *testing.T) {
	setupEventStoreTest(t)
	baseDir := getBaseDir()
	SaveItem(MediaItem{ID: "tt992401", Type: MediaTypeTV, Title: "Torrent Show"})
	SaveItem(MediaItem{ID: "tt992402", Type: MediaTypeMovie, Title: "Torrent Movie"})
	markTorrentPlayed(t, baseDir, "tt992401")
	markTorrentPlayed(t, baseDir, "tt992402")

	require.Equal(t, string(watchlistapi.WatchOrderStoredEntryStatusStateInProgress), rowStatus(t, WatchOrderRecord{
		AniListID: 90, WatchlistID: "tt992401", Title: "Torrent Show",
		Items: []WatchOrderStoredEntry{
			{ID: 90, TitleEnglish: "Torrent Show", Format: anilist.MediaFormatTv, StartDate: "2020-01-01", Section: WatchOrderSectionMain},
		},
	}))
	require.Equal(t, string(watchlistapi.WatchOrderStoredEntryStatusStateInProgress), rowStatus(t, WatchOrderRecord{
		WatchlistID: "tt992402", Title: "Torrent Movie",
		Items: []WatchOrderStoredEntry{
			{ID: 91, TitleEnglish: "Torrent Movie", Format: anilist.MediaFormatMovie, StartDate: "2020-01-01", Section: WatchOrderSectionMain},
		},
	}))
}
