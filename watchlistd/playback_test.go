package watchlist

import (
	"context"
	"net/http"
	"os"
	"path/filepath"
	"testing"

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	history "github.com/actions-bot-builder/dotfiles/watchlistd/media/history"
	lan "github.com/actions-bot-builder/dotfiles/watchlistd/media/lan"
	playback "github.com/actions-bot-builder/dotfiles/watchlistd/media/playback"
	storage "github.com/actions-bot-builder/dotfiles/watchlistd/storage"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
	"github.com/stretchr/testify/assert"
	"github.com/stretchr/testify/require"
)

func TestMergeLocalWatchHistoryKeepsTheFurthestPosition(t *testing.T) {
	episode := "/media/Furthest/Furthest Show S01E05.mkv"
	previous := []history.LocalShowWatchHistory{{
		ID: "tt_furthest", Title: "Furthest Show",
		LastWatchedAt:       mustParseTime(t, "2020-11-06T17:25:42Z"),
		LastWatchedPath:     episode,
		LastWatchedPosition: ptr(944.944),
	}}
	current := []history.LocalShowWatchHistory{{
		ID: "tt_furthest", Title: "Furthest Show",
		LastWatchedAt:       mustParseTime(t, "2020-11-06T17:25:52Z"),
		LastWatchedPath:     episode,
		LastWatchedPosition: ptr(928.219),
	}}

	merged := history.MergeLocalWatchHistory(previous, current)
	require.Len(t, merged, 1)
	require.Equal(t, mustParseTime(t, "2020-11-06T17:25:52Z"), merged[0].LastWatchedAt,
		"the newest play still decides when the show was last watched")
	require.NotNil(t, merged[0].LastWatchedPosition)
	assert.Equal(t, 944.944, *merged[0].LastWatchedPosition,
		"a stale session closing later must not undo the progress that played on")
}

func TestMergeWatchHistoryKeepsTorrentReopenDataAcrossPathShapes(t *testing.T) {
	source := "magnet:?xt=urn:btih:b98d052627028ea200963d5cb90b74c4d4cb22b2"
	previous := history.LocalShowWatchHistory{
		ID: "tt_shape", Title: "Shape Show",
		TorrentLastWatchedAt:       mustParseTime(t, "2020-11-20T10:00:00Z"),
		TorrentLastWatchedPath:     "Show.S02E05.mkv",
		TorrentLastWatchedPosition: ptr(300.0),
		TorrentLastWatchedSource:   &source,
		TorrentLastWatchedHash:     ptr("b98d052627028ea200963d5cb90b74c4d4cb22b2"),
		TorrentLastWatchedFileID:   ptr(int64(5)),
	}
	current := history.LocalShowWatchHistory{
		ID: "tt_shape", Title: "Shape Show",
		TorrentLastWatchedAt:       mustParseTime(t, "2020-11-20T10:01:00Z"),
		TorrentLastWatchedPath:     "Season 2/Show.S02E05.mkv",
		TorrentLastWatchedPosition: ptr(400.0),
	}

	merged := history.MergeLocalWatchHistory([]history.LocalShowWatchHistory{previous}, []history.LocalShowWatchHistory{current})
	require.Len(t, merged, 1)
	assert.Equal(t, "Season 2/Show.S02E05.mkv", merged[0].TorrentLastWatchedPath)
	require.NotNil(t, merged[0].TorrentLastWatchedPosition)
	assert.Equal(t, 400.0, *merged[0].TorrentLastWatchedPosition)
	require.NotNil(t, merged[0].TorrentLastWatchedSource, "a stop without the magnet keeps the reopen source")
	assert.Equal(t, source, *merged[0].TorrentLastWatchedSource)
	require.NotNil(t, merged[0].TorrentLastWatchedFileID)
	assert.Equal(t, int64(5), *merged[0].TorrentLastWatchedFileID)
}

func TestMergeWatchHistoryDoesNotBleedBetweenFolders(t *testing.T) {
	source := "magnet:?xt=urn:btih:b98d052627028ea200963d5cb90b74c4d4cb22b2"
	previous := history.LocalShowWatchHistory{
		ID: "tt_folders", Title: "Folder Show",
		TorrentLastWatchedAt:       mustParseTime(t, "2020-11-20T10:00:00Z"),
		TorrentLastWatchedPath:     "Season 1/01.mkv",
		TorrentLastWatchedPosition: ptr(900.0),
		TorrentLastWatchedSource:   &source,
		TorrentLastWatchedFileID:   ptr(int64(1)),
	}
	current := history.LocalShowWatchHistory{
		ID: "tt_folders", Title: "Folder Show",
		TorrentLastWatchedAt:       mustParseTime(t, "2020-11-20T10:01:00Z"),
		TorrentLastWatchedPath:     "Season 2/01.mkv",
		TorrentLastWatchedPosition: ptr(50.0),
	}

	merged := history.MergeLocalWatchHistory([]history.LocalShowWatchHistory{previous}, []history.LocalShowWatchHistory{current})
	require.Len(t, merged, 1)
	assert.Equal(t, "Season 2/01.mkv", merged[0].TorrentLastWatchedPath)
	require.NotNil(t, merged[0].TorrentLastWatchedPosition)
	assert.Equal(t, 50.0, *merged[0].TorrentLastWatchedPosition,
		"an identically named file in another season is a different episode")
	assert.Nil(t, merged[0].TorrentLastWatchedSource)
	assert.Nil(t, merged[0].TorrentLastWatchedFileID)
}

func TestRecordPlaybackReport(t *testing.T) {
	t.Run("stores stop and ignores pause or backward shutdown", func(t *testing.T) {
		baseDir := newTestStorage(t)
		storage.SaveItem(core.MediaItem{ID: "tt_report", Type: core.MediaTypeTV, Title: "Reported Show"})
		episode := "/media/Reported Show/Reported Show S01E05.mkv"
		playedAt := mustParseTime(t, "2020-11-06T17:25:42Z")

		ids, err := playback.RecordPlaybackReport(context.Background(), baseDir, playback.PlaybackReport{
			Path: episode, Position: 944.944, Duration: 1432.021, Event: playback.PlaybackEventStop, PlayedAt: playedAt,
		})
		require.NoError(t, err)
		require.Equal(t, []string{"tt_report"}, ids)

		item := storage.GetItem("tt_report")
		require.NotNil(t, item)
		assert.Equal(t, playedAt, *item.LastWatchedAt)
		assert.Equal(t, episode, *item.LastWatchedPath)
		assert.Equal(t, 944.944, *item.LastWatchedPosition)

		hostname, err := os.Hostname()
		require.NoError(t, err)
		published := history.ReadWatchHistorySnapshot(history.GetHistoryFilePath(baseDir, hostname))
		require.Len(t, published, 1)
		assert.Equal(t, 944.944, *published[0].LastWatchedPosition)

		for _, r := range []playback.PlaybackReport{
			{Path: episode, Position: 944.944, Event: playback.PlaybackEventPause},
			{Path: episode, Position: 928.219, Event: playback.PlaybackEventShutdown},
		} {
			ids, err = playback.RecordPlaybackReport(context.Background(), baseDir, r)
			require.NoError(t, err)
			assert.Empty(t, ids)
		}
		assert.Equal(t, 944.944, *storage.GetItem("tt_report").LastWatchedPosition)
	})

	t.Run("keeps stop when file is opened", func(t *testing.T) {
		baseDir := newTestStorage(t)
		storage.SaveItem(core.MediaItem{ID: "tt_opened", Type: core.MediaTypeTV, Title: "Opened Show"})
		episode := "/media/Opened Show/Opened Show S01E02.mkv"
		_, err := playback.RecordPlaybackReport(context.Background(), baseDir, playback.PlaybackReport{Path: episode, Position: 944.944, Event: playback.PlaybackEventStop})
		require.NoError(t, err)
		_, err = playback.RecordPlaybackReport(context.Background(), baseDir, playback.PlaybackReport{Path: episode, Position: 0, Event: playback.PlaybackEventPlay})
		require.NoError(t, err)
		item := storage.GetItem("tt_opened")
		assert.Equal(t, episode, *item.LastWatchedPath)
		assert.Equal(t, 944.944, *item.LastWatchedPosition)
	})

	t.Run("uses reported item id", func(t *testing.T) {
		baseDir := newTestStorage(t)
		storage.SaveItem(core.MediaItem{ID: "tt_named", Type: core.MediaTypeTV, Title: "Named Show"})
		ids, err := playback.RecordPlaybackReport(context.Background(), baseDir, playback.PlaybackReport{
			ItemID: "tt_named", Path: "/media/whatever/[Subs] unrelated episode.mkv", Position: 120, Event: playback.PlaybackEventStop,
		})
		require.NoError(t, err)
		require.Equal(t, []string{"tt_named"}, ids)
		assert.Equal(t, 120.0, *storage.GetItem("tt_named").LastWatchedPosition)
	})

	t.Run("ignores unwatched files", func(t *testing.T) {
		baseDir := newTestStorage(t)
		storage.SaveItem(core.MediaItem{ID: "tt_tracked", Type: core.MediaTypeTV, Title: "Tracked Show"})
		ids, err := playback.RecordPlaybackReport(context.Background(), baseDir, playback.PlaybackReport{
			Path: "/media/Unrelated/Something Else.mkv", Position: 300, Event: playback.PlaybackEventStop,
		})
		require.NoError(t, err)
		assert.Empty(t, ids)
		entries, readErr := os.ReadDir(history.GetHistoryDir(baseDir))
		if readErr == nil {
			require.Empty(t, entries)
		}
	})
}

func TestRecordPlaybackReportMatchesThroughTheMarkedFolder(t *testing.T) {
	baseDir := newTestStorage(t)
	lan.InvalidateLocalPathCache()

	showDir := filepath.Join(baseDir, "media", "Polar Opposites", "Season 1")
	require.NoError(t, os.MkdirAll(showDir, 0o755))
	episode := filepath.Join(showDir, "[ExampleGroup] Example Series - S01E08.mkv")
	require.NoError(t, os.WriteFile(episode, []byte("episode"), 0o644))
	require.NoError(t, os.WriteFile(
		filepath.Join(baseDir, lan.MarkedFoldersFilename),
		[]byte(`["`+filepath.Join(baseDir, "media")+`"]`), 0o644,
	))

	storage.SaveItem(core.MediaItem{ID: "tt_folder_report", Type: core.MediaTypeTV, Title: "Polar Opposites"})

	ids, err := playback.RecordPlaybackReport(context.Background(), baseDir, playback.PlaybackReport{
		Path: episode, Position: 944.944, Event: playback.PlaybackEventStop,
	})
	require.NoError(t, err)
	require.Equal(t, []string{"tt_folder_report"}, ids)

	item := storage.GetItem("tt_folder_report")
	require.NotNil(t, item)
	require.NotNil(t, item.LastWatchedPath)
	assert.Equal(t, episode, *item.LastWatchedPath)
}

func TestMatchWatchItemIDsUsesTheTrackedFolder(t *testing.T) {
	played := "/media/anime/[ExampleGroup] Example Series - S01E08.mkv"

	withFolder := history.MatchWatchItemIDs(history.WatchShowMatchers([]core.MediaItem{{
		ID: "tt_folder", Title: "Polar Opposites", LocalPath: "/media/anime",
	}}), played)
	assert.Equal(t, []string{"tt_folder"}, withFolder)

	withoutFolder := history.MatchWatchItemIDs(history.WatchShowMatchers([]core.MediaItem{{
		ID: "tt_folder", Title: "Polar Opposites",
	}}), played)
	assert.Empty(t, withoutFolder, "the title is not in the release name, so only the folder can match")
}

func TestAPIRecordPlaybackStoresTheStop(t *testing.T) {
	handler, _, _ := setupTestApp(t)
	addItem(t, handler, core.CreateItemPayload{
		ID:    "tt_api_playback",
		Title: "API Playback Show",
		Type:  core.MediaTypeTV,
	})

	episode := "/media/API Playback Show/API Playback Show S01E02.mkv"
	recorder := doJSON(t, handler, http.MethodPost, "/api/playback", map[string]any{
		"path":     episode,
		"position": 944.944,
		"duration": 1432.021,
		"event":    playback.PlaybackEventStop,
	})
	requireStatus(t, recorder, http.StatusOK)
	assert.Equal(t, []string{"tt_api_playback"}, decodeJSON[watchlistapi.PlaybackResult](t, recorder).Items)

	item := storage.GetItem("tt_api_playback")
	require.NotNil(t, item)
	require.NotNil(t, item.LastWatchedPosition)
	assert.Equal(t, 944.944, *item.LastWatchedPosition)
	require.NotNil(t, item.LastWatchedPath)
	assert.Equal(t, episode, *item.LastWatchedPath)

	recorder = doJSON(t, handler, http.MethodPost, "/api/playback", map[string]any{
		"path":     episode,
		"position": 928.219,
		"event":    playback.PlaybackEventShutdown,
	})
	requireStatus(t, recorder, http.StatusOK)
	assert.Empty(t, decodeJSON[watchlistapi.PlaybackResult](t, recorder).Items)
	item = storage.GetItem("tt_api_playback")
	require.NotNil(t, item.LastWatchedPosition)
	assert.Equal(t, 944.944, *item.LastWatchedPosition)

	list := do(t, handler, http.MethodGet, "/api/items/tt_api_playback", nil)
	requireStatus(t, list, http.StatusOK)
	require.Equal(t, 944.944, *decodeJSON[core.MediaItem](t, list).LastWatchedPosition)
}

func TestTorrentPlaybackStoresHowToReopenTheRelease(t *testing.T) {
	handler, _, _ := setupTestApp(t)
	addItem(t, handler, core.CreateItemPayload{
		ID:    "tt_torrent_reopen",
		Title: "Reopen Show",
		Type:  core.MediaTypeTV,
	})

	hash := "b98d052627028ea200963d5cb90b74c4d4cb22b2"
	source := "magnet:?xt=urn:btih:" + hash + "&dn=Reopen.Show.S02.1080p"
	stream := "http://127.0.0.1:8090/stream/reopen.show.s02e05.mkv?link=" + hash +
		"&index=5&play=1"

	recorder := doJSON(t, handler, http.MethodPost, "/api/playback", map[string]any{
		"path":           stream,
		"position":       0,
		"event":          playback.PlaybackEventPlay,
		"item_id":        "tt_torrent_reopen",
		"torrent_source": source,
	})
	requireStatus(t, recorder, http.StatusOK)

	item := storage.GetItem("tt_torrent_reopen")
	require.NotNil(t, item)
	require.NotNil(t, item.TorrentLastWatchedSource)
	assert.Equal(t, source, *item.TorrentLastWatchedSource)
	require.NotNil(t, item.TorrentLastWatchedHash)
	assert.Equal(t, hash, *item.TorrentLastWatchedHash)
	require.NotNil(t, item.TorrentLastWatchedFileID)
	assert.Equal(t, int64(5), *item.TorrentLastWatchedFileID)
	require.NotNil(t, item.TorrentLastWatchedPath)
	assert.Equal(t, "reopen.show.s02e05.mkv", *item.TorrentLastWatchedPath)

	// A later stop report carries no magnet; the reopen source must survive. It
	// does carry the relative path, which keeps the season folder the URL lost.
	recorder = doJSON(t, handler, http.MethodPost, "/api/playback", map[string]any{
		"path":         stream,
		"position":     631.5,
		"event":        playback.PlaybackEventStop,
		"item_id":      "tt_torrent_reopen",
		"torrent_file": "Season 2/reopen.show.s02e05.mkv",
	})
	requireStatus(t, recorder, http.StatusOK)

	item = storage.GetItem("tt_torrent_reopen")
	require.NotNil(t, item)
	require.NotNil(t, item.TorrentLastWatchedSource)
	assert.Equal(t, source, *item.TorrentLastWatchedSource)
	require.NotNil(t, item.TorrentLastWatchedPosition)
	assert.Equal(t, 631.5, *item.TorrentLastWatchedPosition)
	require.NotNil(t, item.TorrentLastWatchedFileID)
	assert.Equal(t, int64(5), *item.TorrentLastWatchedFileID)
	require.NotNil(t, item.TorrentLastWatchedPath)
	assert.Equal(t, "Season 2/reopen.show.s02e05.mkv", *item.TorrentLastWatchedPath)
}

// A peer's served copy is history on the host that owns it: the reporter sends
// that host's path, so a LAN media URL must not become a torrent stream.
func TestPeerMediaURLIsNotTorrentPlayback(t *testing.T) {
	baseDir := newTestStorage(t)
	storage.SaveItem(core.MediaItem{ID: "tt_lan_url", Type: core.MediaTypeTV, Title: "LAN Show"})
	peerURL := "http://192.0.2.10:18086/media/tt_lan_url/Season%2001/LAN%20Show%20S01E05.mkv"

	ids, err := playback.RecordPlaybackReport(context.Background(), baseDir, playback.PlaybackReport{
		Path: peerURL, Position: 22.32, Event: playback.PlaybackEventStop, ItemID: "tt_lan_url",
	})
	require.NoError(t, err)
	assert.Empty(t, ids)

	item := storage.GetItem("tt_lan_url")
	require.NotNil(t, item)
	assert.Nil(t, item.TorrentLastWatchedAt)
	assert.Nil(t, item.TorrentLastWatchedPath)
	assert.Nil(t, item.LastWatchedPath)
}

func TestTorrentFilePathMustMatchTheStreamAndStayRelative(t *testing.T) {
	baseDir := newTestStorage(t)
	storage.SaveItem(core.MediaItem{ID: "tt_torrent_path", Type: core.MediaTypeTV, Title: "Path Show"})
	stream := "http://127.0.0.1:8090/stream/Show.S02E05.mkv?link=b98d052627028ea200963d5cb90b74c4d4cb22b2&index=5&play=1"

	for _, torrentFile := range []string{"Season 2/Other.S02E05.mkv", "../Show.S02E05.mkv", "/tmp/Show.S02E05.mkv"} {
		_, err := playback.RecordPlaybackReport(context.Background(), baseDir, playback.PlaybackReport{
			Path: stream, Position: 120, Event: playback.PlaybackEventStop, ItemID: "tt_torrent_path",
			TorrentFile: torrentFile,
		})
		require.NoError(t, err)
		item := storage.GetItem("tt_torrent_path")
		require.NotNil(t, item)
		require.NotNil(t, item.TorrentLastWatchedPath)
		assert.Equal(t, "Show.S02E05.mkv", *item.TorrentLastWatchedPath,
			"a mismatched or escaping path must fall back to the URL name (got %q)", torrentFile)
	}

	_, err := playback.RecordPlaybackReport(context.Background(), baseDir, playback.PlaybackReport{
		Path: stream, Position: 121, Event: playback.PlaybackEventStop, ItemID: "tt_torrent_path",
		TorrentFile: "Season 2/Show.S02E05.mkv",
	})
	require.NoError(t, err)
	assert.Equal(t, "Season 2/Show.S02E05.mkv", *storage.GetItem("tt_torrent_path").TorrentLastWatchedPath)
}

func TestParseTorrentStreamURL(t *testing.T) {
	ref, ok := history.ParseTorrentStreamURL(
		"http://127.0.0.1:8090/stream/Show.S01E02.mkv?link=VGMT4NSHA2AWVOR6EVYXQUGCNSONBWE5&index=7&play=1")
	require.True(t, ok)
	assert.Equal(t, "Show.S01E02.mkv", ref.FileName)
	assert.Equal(t, "a9993e364706816aba3e25717850c26c9cd0d89d", ref.Hash)
	assert.Equal(t, int64(7), ref.FileID)
	assert.True(t, ref.HasFileID)

	// The bundled streamer puts the infohash and file id in the path instead.
	ref, ok = history.ParseTorrentStreamURL(
		"http://127.0.0.1:8787/api/torrents/b98d052627028ea200963d5cb90b74c4d4cb22b2/stream/3/Show.S02E03.mkv")
	require.True(t, ok)
	assert.Equal(t, "Show.S02E03.mkv", ref.FileName)
	assert.Equal(t, "b98d052627028ea200963d5cb90b74c4d4cb22b2", ref.Hash)
	assert.Equal(t, int64(3), ref.FileID)
	assert.True(t, ref.HasFileID)

	// A hash in the path without the stream id names no file to resume, so it
	// must not become a torrent row either.
	_, ok = history.ParseTorrentStreamURL(
		"http://127.0.0.1:8787/api/torrents/b98d052627028ea200963d5cb90b74c4d4cb22b2/Show.S02E03.mkv")
	assert.False(t, ok)
	_, ok = history.ParseTorrentStreamURL("http:///stream/")
	assert.False(t, ok, "a stream-shaped URL without a host is malformed")

	_, ok = history.ParseTorrentStreamURL("/media/local/Show.S01E02.mkv")
	assert.False(t, ok)
}

func TestTorrentPlaybackReadsTheBundledStreamerFilePathID(t *testing.T) {
	handler, _, _ := setupTestApp(t)
	addItem(t, handler, core.CreateItemPayload{
		ID:    "tt_bundled_stream",
		Title: "Bundled Show",
		Type:  core.MediaTypeTV,
	})

	hash := "b98d052627028ea200963d5cb90b74c4d4cb22b2"
	stream := "http://127.0.0.1:8787/api/torrents/" + hash + "/stream/3/Show.S02E03.mkv"
	recorder := doJSON(t, handler, http.MethodPost, "/api/playback", map[string]any{
		"path":     stream,
		"position": 42,
		"event":    playback.PlaybackEventStop,
		"item_id":  "tt_bundled_stream",
	})
	requireStatus(t, recorder, http.StatusOK)

	item := storage.GetItem("tt_bundled_stream")
	require.NotNil(t, item)
	require.NotNil(t, item.TorrentLastWatchedFileID)
	assert.Equal(t, int64(3), *item.TorrentLastWatchedFileID)
	require.NotNil(t, item.TorrentLastWatchedHash)
	assert.Equal(t, hash, *item.TorrentLastWatchedHash)
	require.NotNil(t, item.TorrentLastWatchedPath)
	assert.Equal(t, "Show.S02E03.mkv", *item.TorrentLastWatchedPath)
}
