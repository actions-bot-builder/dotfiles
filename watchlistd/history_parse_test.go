package watchlist

import (
	"context"
	"encoding/json/jsontext"
	"encoding/json/v2"
	"errors"
	"os"
	"path/filepath"
	"testing"
	"time"

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	history "github.com/actions-bot-builder/dotfiles/watchlistd/media/history"
	playback "github.com/actions-bot-builder/dotfiles/watchlistd/media/playback"
	storage "github.com/actions-bot-builder/dotfiles/watchlistd/storage"
	"github.com/stretchr/testify/assert"
	"github.com/stretchr/testify/require"
)

type playbackReadFailureStore struct {
	*storage.JSONLStore
	err error
}

func (store *playbackReadFailureStore) ViewState(context.Context, func(core.WatchlistState, string)) error {
	return store.err
}

func TestParseMpvHistoryLine(t *testing.T) {
	tests := []struct {
		name           string
		line           string
		expectedPath   string
		expectedStream bool
		hasTimestamp   bool
	}{
		{
			name:         "ISO date in brackets with pipe metadata",
			line:         "[2020-10-01 10:00:00] /home/user/Videos/Show.mkv | length=1234 | time=50",
			expectedPath: "/home/user/Videos/Show.mkv",
			hasTimestamp: true,
		},
		{
			name:         "Custom date with weekday and month name",
			line:         "[Friday/October 23/10/2026 19:06:01] /home/testuser/Vaults/movie.mp4 | length=12.2 | time=-0",
			expectedPath: "/home/testuser/Vaults/movie.mp4",
			hasTimestamp: true,
		},
		{
			name:         "dd/MMM/yy date in brackets",
			line:         "[01/Oct/26 10:00:00] /path/to/ep1.mkv",
			expectedPath: "/path/to/ep1.mkv",
			hasTimestamp: true,
		},
		{
			name:         "Quoted path without pipe",
			line:         `[2020-10-05 12:30:00] "/home/user/Media/My Show/ep2.mkv"`,
			expectedPath: "/home/user/Media/My Show/ep2.mkv",
			hasTimestamp: true,
		},
		{
			name:         "Trailing parentheses stripped",
			line:         "[2020-10-05 12:30:00] /home/user/Media/Show (2020) (extra)",
			expectedPath: "/home/user/Media/Show (2020)",
			hasTimestamp: true,
		},
		{
			name:           "Torrent stream stores the served file name, not the title",
			line:           `[2020-11-20 16:24:56] "Example Series B" | http://127.0.0.1:8090/stream/%5BExampleGroup%5D%20Example Series B%20-%2002v2%20%5BA1B2C3D4%5D.mkv | length=1420 | time=374`,
			expectedPath:   "[ExampleGroup] Example Series B - 02v2 [A1B2C3D4].mkv",
			expectedStream: true,
			hasTimestamp:   true,
		},
		{
			name:           "Unquoted stream URL is still a torrent",
			line:           "[2020-11-20 16:24:56] http://torrserver/stream/Show%20S01E02.mkv | time=10",
			expectedPath:   "Show S01E02.mkv",
			expectedStream: true,
			hasTimestamp:   true,
		},
		{
			name:           "TorrServer URLs from the log may contain literal spaces",
			line:           `[Friday/November 20/11/2020 16:24:56] "Example Series B" | http://127.0.0.1:8090/stream/%5BExampleGroup%5D Example Series B - 01v2 %5B346DABB1%5D.mkv?link=ff&index=1&play=1 | length=1557.077 | time=115.073`,
			expectedPath:   "[ExampleGroup] Example Series B - 01v2 [346DABB1].mkv",
			expectedStream: true,
			hasTimestamp:   true,
		},
		{
			name:         "Empty line",
			line:         "   ",
			expectedPath: "",
			hasTimestamp: false,
		},
	}

	for _, tc := range tests {
		t.Run(tc.name, func(t *testing.T) {
			entry, ok := history.ParseMpvHistoryLine(tc.line)
			if tc.expectedPath == "" {
				assert.False(t, ok)
				return
			}
			assert.True(t, ok)
			assert.Equal(t, tc.expectedPath, entry.Path)
			assert.Equal(t, tc.expectedStream, entry.Stream)
			if tc.hasTimestamp {
				assert.False(t, entry.Timestamp.IsZero())
			}
		})
	}
}

// mpv logs the URL it was handed, so a LAN play leaves a peer's media URL in the
// log. It names no file on this host and must not become a torrent resume.
func TestPeerMediaURLInMpvLogIsNotHistory(t *testing.T) {
	peerURL := "http://192.0.2.10:18086/media/tt0000000/Season%2001/%5BExampleGroup%5D%20" +
		"Example%20Series%20C%20S01E03.mkv"
	lanLine := `[Saturday/December 05/12/2026 16:13:15] "S01E03 · Example Series C S01E03.mkv" | ` +
		peerURL + " | length=1982.616 | time=22.32"
	_, ok := history.ParseMpvHistoryLine(lanLine)
	assert.False(t, ok)

	// The webdav URL older builds played is the same file, browsed instead.
	webdavLine := "[Saturday/December 05/12/2026 14:52:29] webdav://192.0.2.10:18086/media/" +
		"tt7000004/ep.mkv | length=1420.927 | time=6.673"
	_, ok = history.ParseMpvHistoryLine(webdavLine)
	assert.False(t, ok)

	// A TorrServer-style stream still is one, with or without the infohash.
	streamLine := "[2020-11-20 16:24:56] \"Example Series B\" | http://127.0.0.1:8090/stream/" +
		"Example Series B%20-%2001v2.mkv | length=1420 | time=374.916"
	entry, ok := history.ParseMpvHistoryLine(streamLine)
	require.True(t, ok)
	assert.True(t, entry.Stream)
	assert.Equal(t, "Example Series B - 01v2.mkv", entry.Path)
}

func TestExportIgnoresPeerMediaURLs(t *testing.T) {
	baseDir := newTestStorage(t)
	storage.SaveItem(core.MediaItem{ID: "tt_lan_log", Type: core.MediaTypeTV, Title: "Example Series C"})

	mpvPath := filepath.Join(baseDir, "mpvHistory.log")
	t.Setenv("MPV_HISTORY_PATH", mpvPath)
	peerURL := "http://192.0.2.10:18086/media/tt_lan_log/Season%2001/Lord%20of%20Mysteries%20S01E03.mkv"
	require.NoError(t, os.WriteFile(mpvPath, []byte(
		`[2020-12-05 16:13:15] "S01E03 · Example Series C S01E03.mkv" | `+peerURL+
			" | length=1982.616 | time=22.32\n",
	), 0o644))

	exported, err := history.ExportLocalWatchHistory(context.Background(), baseDir, "lan-host", true)
	require.NoError(t, err)
	require.True(t, exported)

	item := storage.GetItem("tt_lan_log")
	require.NotNil(t, item)
	assert.Nil(t, item.TorrentLastWatchedAt)
	assert.Nil(t, item.TorrentLastWatchedPath)
	assert.Nil(t, item.LastWatchedPath)
}

func TestTorrentPlaybackDoesNotOverwriteLocalHistory(t *testing.T) {
	baseDir := newTestStorage(t)
	storage.SaveItem(core.MediaItem{ID: "tt_bake", Type: core.MediaTypeTV, Title: "Example Series B"})

	mpvPath := filepath.Join(baseDir, "mpvHistory.log")
	t.Setenv("MPV_HISTORY_PATH", mpvPath)
	localPath := "/mnt/example-volume/torrents/[ExampleGroup] Example Series B (BD 1080p)/01 - Example Series B/[ExampleGroup] Example Series B - 02v2 [A1B2C3D4].mkv"
	streamURL := "http://127.0.0.1:8090/stream/%5BExampleGroup%5D%20Example Series B%20-%2001v2%20%5B346DABB1%5D.mkv"
	require.NoError(t, os.WriteFile(mpvPath, []byte(
		"[2020-11-18 17:26:23] "+localPath+" | length=1420 | time=8.925\n"+
			"[2020-11-20 16:24:56] \"Example Series B\" | "+streamURL+" | length=1420 | time=374.916\n",
	), 0o644))

	exported, err := history.ExportLocalWatchHistory(context.Background(), baseDir, "stream-host", true)
	require.NoError(t, err)
	require.True(t, exported)

	item := storage.GetItem("tt_bake")
	require.NotNil(t, item)
	require.NotNil(t, item.LastWatchedAt)
	require.NotNil(t, item.LastWatchedPath)
	assert.Equal(t, localPath, *item.LastWatchedPath, "the stream must not replace the local file")
	require.NotNil(t, item.LastWatchedPosition)
	assert.Equal(t, 8.925, *item.LastWatchedPosition)

	require.NotNil(t, item.TorrentLastWatchedAt)
	require.NotNil(t, item.TorrentLastWatchedPath)
	assert.Equal(t, "[ExampleGroup] Example Series B - 01v2 [346DABB1].mkv", *item.TorrentLastWatchedPath)
	require.NotNil(t, item.TorrentLastWatchedPosition)
	assert.Equal(t, 374.916, *item.TorrentLastWatchedPosition)
}

func TestRecordPlaybackReportStoresStreamsUnderTorrentKeys(t *testing.T) {
	baseDir := newTestStorage(t)
	storage.SaveItem(core.MediaItem{ID: "tt_stream", Type: core.MediaTypeTV, Title: "Example Series B"})

	ids, err := playback.RecordPlaybackReport(context.Background(), baseDir, playback.PlaybackReport{
		Path:     "http://127.0.0.1:8090/stream/%5BExampleGroup%5D%20Example Series B%20-%2001v2%20%5B346DABB1%5D.mkv",
		Position: 374.916, Event: playback.PlaybackEventStop, PlayedAt: mustParseTime(t, "2020-11-20T15:24:56Z"),
	})
	require.NoError(t, err)
	require.Equal(t, []string{"tt_stream"}, ids)

	item := storage.GetItem("tt_stream")
	require.NotNil(t, item)
	assert.Nil(t, item.LastWatchedAt)
	assert.Nil(t, item.LastWatchedPath, "stream playback must not create a local path")
	require.NotNil(t, item.TorrentLastWatchedPath)
	assert.Equal(t, "[ExampleGroup] Example Series B - 01v2 [346DABB1].mkv", *item.TorrentLastWatchedPath)
	require.NotNil(t, item.TorrentLastWatchedPosition)
	assert.Equal(t, 374.916, *item.TorrentLastWatchedPosition)
}

func TestRecordPlaybackReportDoesNotAcknowledgeAStorageReadFailure(t *testing.T) {
	for _, tc := range []struct {
		name   string
		itemID string
	}{
		{name: "with item id", itemID: "tt7000091"},
		{name: "without item id", itemID: ""},
	} {
		t.Run(tc.name, func(t *testing.T) {
			store := setupEventStoreTest(t)
			const id = "tt7000091"
			storage.SaveItem(core.MediaItem{ID: id, Type: core.MediaTypeTV, Title: "Read failure show"})
			core.SetEventStore(&playbackReadFailureStore{JSONLStore: store, err: errors.New("journal read failed")})

			_, err := playback.RecordPlaybackReport(context.Background(), core.GetBaseDir(), playback.PlaybackReport{
				Path: "/media/Read failure show S01E01.mkv", ItemID: tc.itemID, Position: 30,
			})
			require.ErrorContains(t, err, "load watchlist items for playback report")
		})
	}
}

func mustParseLocalLogTime(t *testing.T, value string) time.Time {
	t.Helper()
	parsed, err := time.ParseInLocation(history.MpvLocalTimestampLayout, value, time.Local)
	require.NoError(t, err)
	return parsed.UTC()
}

func TestLegacyPlaybackEventsReplayAsNoOps(t *testing.T) {
	initial, err := json.Marshal(core.MediaItem{ID: "tt_legacy", Title: "Legacy Show"})
	require.NoError(t, err)

	state, err := core.ReplayEvents([]core.Event{
		{
			ID: "upsert", Lamport: 1, Type: core.EventItemUpsert, ItemID: "tt_legacy",
			Payload: core.EventPayloadData{core.ItemUpsertItemKey: initial, core.ItemUpsertPartialKey: jsontext.Value("false")},
		},
		{
			ID: "playback", Lamport: 2, Type: core.EventItemPlaybackSet, ItemID: "tt_legacy",
			Timestamp: mustParseTime(t, "2020-10-07T21:00:00Z"),
			Payload: core.EventPayloadData{
				core.EventPlaybackWatchedAtKey: jsontext.Value(`"2020-10-07T21:00:00Z"`),
				core.EventPlaybackPathKey:      jsontext.Value(`"/media/Legacy/Legacy Show S01E01.mkv"`),
				core.EventPlaybackPositionKey:  jsontext.Value("600"),
			},
		},
	})
	require.NoError(t, err)

	item, ok := state.Items["tt_legacy"]
	require.True(t, ok)
	require.Nil(t, item.LastWatchedAt, "history files, not the journal, own playback")
	require.Nil(t, item.LastWatchedPath)
	require.Nil(t, item.LastWatchedPosition)
}

func mustParseTime(t *testing.T, value string) time.Time {
	t.Helper()
	parsed, err := time.Parse(time.RFC3339, value)
	require.NoError(t, err)
	return parsed
}

func TestParseMpvHistoryPosition(t *testing.T) {
	tests := []struct {
		line     string
		expected float64
		found    bool
	}{
		{line: "/media/Show/ep1.mkv | length=1433.62 | time=493.159", expected: 493.159, found: true},
		{line: "/media/Show/ep1.mkv | length=1400 | time=0", expected: 0, found: true},
		// A stop at the very start is logged as -0; it must not become a second
		// representation of zero.
		{line: "/media/Show/ep1.mkv | length=1400 | time=-0", expected: 0, found: true},
		{line: "/media/Show/ep1.mkv | length=1400", found: false},
		{line: "/media/Show/ep1.mkv", found: false},
	}

	for _, tc := range tests {
		position, found := history.ParseMpvHistoryPosition(tc.line)
		assert.Equal(t, tc.found, found, tc.line)
		if found {
			assert.Equal(t, tc.expected, position, tc.line)
		}
	}
}

// A stop belongs to one file: the newest entry may be a playlist add without a
// position, or a position logged for an older episode.
func TestCollectLocalWatchHistoryIgnoresResumePlaceholder(t *testing.T) {
	baseDir := newTestStorage(t)

	storage.SaveItem(core.MediaItem{ID: "tt_resume", Type: core.MediaTypeTV, Title: "Resume Show"})
	episode := "/media/Resume Show/Resume Show S01E04.mkv"
	mpvPath := filepath.Join(baseDir, "mpvHistory.log")
	require.NoError(t, os.WriteFile(mpvPath, []byte(
		"[2020-10-01 20:00:00] "+episode+" | length=1400 | time=880\n"+
			"[2020-10-02 21:00:00] "+episode+" | length=1400 | time=0\n",
	), 0o644))

	shows, err := history.CollectLocalWatchHistory(context.Background(), mpvPath)
	require.NoError(t, err)
	require.Len(t, shows, 1)
	require.NotNil(t, shows[0].LastWatchedPosition,
		"opening a file must not report the position it was resumed from as 0")
	assert.Equal(t, 880.0, *shows[0].LastWatchedPosition)
	loggedAt, err := time.ParseInLocation(history.MpvLocalTimestampLayout, "2020-10-02 21:00:00", time.Local)
	require.NoError(t, err)
	assert.Equal(t, loggedAt.UTC(), shows[0].LastWatchedAt,
		"the newer line still marks when the file was last played")
}
