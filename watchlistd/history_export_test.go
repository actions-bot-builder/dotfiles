package watchlist

import (
	"context"
	"encoding/json/jsontext"
	"encoding/json/v2"
	"os"
	"path/filepath"
	"testing"
	"time"

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	history "github.com/actions-bot-builder/dotfiles/watchlistd/media/history"
	storage "github.com/actions-bot-builder/dotfiles/watchlistd/storage"
	"github.com/stretchr/testify/assert"
	"github.com/stretchr/testify/require"
)

func TestExportLocalWatchHistory(t *testing.T) {
	t.Run("exports newest episodes and respects interval", func(t *testing.T) {
		baseDir, _ := setupMpvHistoryTest(t, `[2020-10-01 10:00:00] /mount/media/LocalShow1/ep1.mkv | length=1200 | time=100
[2020-10-05 15:30:00] /mount/media/LocalShow1/ep2.mkv | length=1200 | time=200
[Friday/October 23/10/2026 19:06:01] /mount/media/LocalShow2 - S01E01.mkv | length=1400 | time=300
[2020-10-24 10:00:00] /mount/media/Unrelated/movie.mkv
`)
		storage.SaveItem(core.MediaItem{ID: "tt_show_1", Type: core.MediaTypeTV, Title: "LocalShow1"})
		storage.SaveItem(core.MediaItem{ID: "tt_show_2", Type: core.MediaTypeTV, Title: "LocalShow2"})

		ctx := context.Background()
		hostname := "test-host"
		exported, err := history.ExportLocalWatchHistory(ctx, baseDir, hostname, false)
		require.NoError(t, err)
		assert.True(t, exported)

		historyFile := history.GetHistoryFilePath(baseDir, hostname)
		require.FileExists(t, historyFile)
		data, err := os.ReadFile(historyFile)
		require.NoError(t, err)
		var snapshot history.LocalWatchHistorySnapshot
		require.NoError(t, json.Unmarshal(data, &snapshot))
		assert.Equal(t, hostname, snapshot.Hostname)
		require.Len(t, snapshot.Shows, 2)
		assert.Equal(t, "tt_show_1", snapshot.Shows[0].ID)
		assert.Equal(t, "LocalShow1", snapshot.Shows[0].Title)
		require.NotEmpty(t, snapshot.Shows[0].ViewHistory)
		assert.Equal(t, hostname, snapshot.Shows[0].ViewHistory[0].Hostname)
		assert.Equal(t, mustParseLocalLogTime(t, "2020-10-05 15:30:00"), snapshot.Shows[0].LastWatchedAt)
		assert.Equal(t, "/mount/media/LocalShow1/ep2.mkv", snapshot.Shows[0].LastWatchedPath)
		assert.Equal(t, "tt_show_2", snapshot.Shows[1].ID)
		assert.Equal(t, "LocalShow2", snapshot.Shows[1].Title)
		assert.Equal(t, "/mount/media/LocalShow2 - S01E01.mkv", snapshot.Shows[1].LastWatchedPath)

		exportedAgain, err := history.ExportLocalWatchHistory(ctx, baseDir, hostname, false)
		require.NoError(t, err)
		assert.False(t, exportedAgain)
		exportedForced, err := history.ExportLocalWatchHistory(ctx, baseDir, hostname, true)
		require.NoError(t, err)
		assert.True(t, exportedForced)

		// Nothing changed, so even a forced export leaves the snapshot (and its
		// exported_at) byte-identical: only the cache stamp moves.
		before, err := os.ReadFile(historyFile)
		require.NoError(t, err)
		_, err = history.ExportLocalWatchHistory(ctx, baseDir, hostname, true)
		require.NoError(t, err)
		after, err := os.ReadFile(historyFile)
		require.NoError(t, err)
		assert.Equal(t, string(before), string(after))
	})

	t.Run("keeps path and position after log is trimmed", func(t *testing.T) {
		episode := filepath.Join(t.TempDir(), "TrimShow - S02E04.mkv")
		require.NoError(t, os.WriteFile(episode, []byte("episode"), 0o644))
		baseDir, mpvPath := setupMpvHistoryTest(t, "[2020-10-07 21:00:00] "+episode+" | length=1433.62 | time=1433.62\n")
		storage.SaveItem(core.MediaItem{ID: "tt_trim", Type: core.MediaTypeTV, Title: "TrimShow"})

		ctx := context.Background()
		exported, err := history.ExportLocalWatchHistory(ctx, baseDir, "trim-host", true)
		require.NoError(t, err)
		require.True(t, exported)

		require.NoError(t, os.Remove(episode))
		require.NoError(t, os.WriteFile(mpvPath, []byte(""), 0o644))
		exported, err = history.ExportLocalWatchHistory(ctx, baseDir, "trim-host", true)
		require.NoError(t, err)
		require.True(t, exported)

		shows := history.ReadWatchHistorySnapshot(history.GetHistoryFilePath(baseDir, "trim-host"))
		require.Len(t, shows, 1)
		assert.Equal(t, "tt_trim", shows[0].ID)
		assert.Equal(t, episode, shows[0].LastWatchedPath)
		assert.Equal(t, mustParseLocalLogTime(t, "2020-10-07 21:00:00"), shows[0].LastWatchedAt)
		assert.Equal(t, 1433.62, *storage.GetItem("tt_trim").LastWatchedPosition)
	})

	t.Run("updates path for newer episode", func(t *testing.T) {
		first := "/media/EpShow/EpShow - S01E01.mkv"
		second := "/media/EpShow/EpShow - S01E02.mkv"
		baseDir, mpvPath := setupMpvHistoryTest(t, "[2020-10-01 20:00:00] "+first+"\n")
		storage.SaveItem(core.MediaItem{ID: "tt_ep", Type: core.MediaTypeTV, Title: "EpShow"})

		ctx := context.Background()
		_, err := history.ExportLocalWatchHistory(ctx, baseDir, "ep-host", true)
		require.NoError(t, err)
		require.NoError(t, os.WriteFile(mpvPath, []byte("[2020-10-01 20:00:00] "+first+"\n[2020-10-08 20:00:00] "+second+"\n"), 0o644))
		_, err = history.ExportLocalWatchHistory(ctx, baseDir, "ep-host", true)
		require.NoError(t, err)

		shows := history.ReadWatchHistorySnapshot(history.GetHistoryFilePath(baseDir, "ep-host"))
		require.Len(t, shows, 1)
		assert.Equal(t, second, shows[0].LastWatchedPath)
	})
}

// A host snapshot can be the only copy of reported playback (including torrent
// resume data the mpv log never saw), so a failed comparison must not authorize
// replacing it with the typed subset merged from the healthy peers.
func TestWatchHistoryExportRefusesUnreadableDestination(t *testing.T) {
	baseDir := newTestStorage(t)
	dir := history.GetHistoryDir(baseDir)
	require.NoError(t, os.MkdirAll(dir, 0o755))

	peer := history.LocalWatchHistorySnapshot{
		Hostname:   "peer-host",
		ExportedAt: time.Date(2026, 11, 1, 0, 0, 0, 0, time.UTC),
		Shows: []history.LocalShowWatchHistory{{
			ID: "tt_peer", Title: "Peer Show",
			LastWatchedAt: time.Date(2026, 11, 1, 0, 0, 0, 0, time.UTC),
		}},
	}
	peerData, err := history.EncodeWatchHistorySnapshot(peer)
	require.NoError(t, err)
	require.NoError(t, os.WriteFile(history.GetHistoryFilePath(baseDir, "peer-host"), peerData, 0o644))

	broken := []byte(`{"hostname":"local-host","shows":[{"id":"tt_only_copy"`)
	path := history.GetHistoryFilePath(baseDir, "local-host")
	require.NoError(t, os.WriteFile(path, broken, 0o644))

	_, err = history.ExportLocalWatchHistory(context.Background(), baseDir, "local-host", true)
	require.Error(t, err)

	after, err := os.ReadFile(path)
	require.NoError(t, err)
	require.Equal(t, broken, after, "an unreadable destination must keep its bytes")
}

func TestWatchHistorySnapshotWritePreservesUnsupportedFields(t *testing.T) {
	baseDir := newTestStorage(t)
	path := history.GetHistoryFilePath(baseDir, "future-host")
	require.NoError(t, os.MkdirAll(history.GetHistoryDir(baseDir), 0o755))
	require.NoError(t, os.WriteFile(path, []byte(`{
  "hostname": "future-host",
  "exported_at": "2020-11-01T00:00:00Z",
  "future_root": {"keep": true},
  "shows": [
    {"id": "tt_a", "title": "A", "last_watched_at": "2020-11-01T00:00:00Z",
     "future_progress": {"season": 4}},
    {"id": "tt_b", "title": "B", "last_watched_at": "2020-11-01T00:00:00Z",
     "last_watched_position": 50, "future_flag": true}
  ]
}`), 0o644))

	now := time.Date(2026, 11, 2, 0, 0, 0, 0, time.UTC)
	shows := []history.LocalShowWatchHistory{
		{ID: "tt_a", Title: "A", LastWatchedAt: now},
		// The typed record clears the position this build wrote earlier.
		{ID: "tt_b", Title: "B", LastWatchedAt: now.Add(-time.Hour)},
	}
	require.NoError(t, history.WriteWatchHistorySnapshot(baseDir, "future-host", shows, now))

	data, err := os.ReadFile(path)
	require.NoError(t, err)
	var root map[string]jsontext.Value
	require.NoError(t, json.Unmarshal(data, &root))
	require.Contains(t, root, "future_root")

	var records []map[string]jsontext.Value
	require.NoError(t, json.Unmarshal(root["shows"], &records))
	require.Len(t, records, 2)
	require.Contains(t, records[0], "future_progress")
	require.Contains(t, records[1], "future_flag")
	require.NotContains(t, records[1], "last_watched_position")

	var stored history.LocalWatchHistorySnapshot
	require.NoError(t, json.Unmarshal(data, &stored))
	require.Len(t, stored.Shows, 2)
	require.Equal(t, now, stored.Shows[0].LastWatchedAt.UTC())
}

func TestExportLocalWatchHistoryIsTheSingleSourceForPlayback(t *testing.T) {
	baseDir := newTestStorage(t)

	storage.SaveItem(core.MediaItem{ID: "tt_play", Type: core.MediaTypeTV, Title: "PlayShow"})

	mpvPath := filepath.Join(baseDir, "mpvHistory.log")
	t.Setenv("MPV_HISTORY_PATH", mpvPath)
	episode := "/media/PlayShow/PlayShow - S01E02.mkv"
	require.NoError(t, os.WriteFile(mpvPath,
		[]byte("[2020-10-07 21:00:00] "+episode+" | length=1400 | time=600\n"), 0o644))

	exported, err := history.ExportLocalWatchHistory(context.Background(), baseDir, "play-host", true)
	require.NoError(t, err)
	require.True(t, exported)

	item := storage.GetItem("tt_play")
	require.NotNil(t, item)
	require.NotNil(t, item.LastWatchedAt)
	require.Equal(t, episode, *item.LastWatchedPath)
	require.NotNil(t, item.LastWatchedPosition)
	require.Equal(t, 600.0, *item.LastWatchedPosition)

	require.NoError(t, os.WriteFile(mpvPath, []byte(
		"[2020-10-07 21:00:00] "+episode+" | length=1400 | time=600\n"+
			"[2020-10-08 22:00:00] "+episode+" | length=1400 | time=1390\n",
	), 0o644))
	exported, err = history.ExportLocalWatchHistory(context.Background(), baseDir, "play-host", true)
	require.NoError(t, err)
	require.True(t, exported)
	item = storage.GetItem("tt_play")
	require.NotNil(t, item.LastWatchedPosition)
	require.Equal(t, 1390.0, *item.LastWatchedPosition,
		"the history file, not the journal, must carry the new position")

	// Compaction must not move playback into the shared snapshot either: the
	// history files are the only source the loader overlays.
	store, ok := core.CurrentEventStore().(*storage.JSONLStore)
	require.True(t, ok)
	compacted, err := store.Compact(context.Background(), true, 1)
	require.NoError(t, err)
	require.True(t, compacted)
	snapshot, err := os.ReadFile(filepath.Join(baseDir, core.SnapshotFilename))
	require.NoError(t, err)
	require.NotContains(t, string(snapshot), "last_watched",
		"playback belongs in history/<host>.json, not the snapshot")
	require.NotContains(t, string(snapshot), "torrent_last_watched")

	// Nothing about playback reaches the event journal.
	events, err := core.CurrentEventStore().Load(context.Background())
	require.NoError(t, err)
	for _, event := range events {
		require.NotEqual(t, core.EventItemPlaybackSet, event.Type)
		if event.Type != core.EventItemUpsert {
			continue
		}
		require.NotContains(t, string(event.Payload[core.ItemUpsertItemKey]), "last_watched",
			"playback must not be persisted in the events directory")
	}
}

// Peer snapshots stay peer-owned while the merged API view keeps their newest
// playback and per-file history visible on this host.
func TestExportLocalWatchHistoryKeepsPeerPlaybackOutOfLocalSnapshot(t *testing.T) {
	baseDir := newTestStorage(t)

	storage.SaveItem(core.MediaItem{ID: "tt_shared", Type: core.MediaTypeTV, Title: "Shared Show"})
	storage.SaveItem(core.MediaItem{ID: "tt_remote_only", Type: core.MediaTypeTV, Title: "Remote Show"})

	episode := "/media/Shared Show/Shared Show S01E01.mkv"
	inCredits := 600.0
	writeWatchHistoryFile(t, baseDir, "peer-a", history.LocalShowWatchHistory{
		ID: "tt_shared", Title: "Shared Show",
		LastWatchedAt:       mustParseTime(t, "2020-10-01T20:00:00Z"),
		LastWatchedPath:     episode,
		LastWatchedPosition: &inCredits,
		ViewHistory: []core.ViewHistoryEntry{{Path: episode, At: mustParseTime(t, "2020-10-01T20:00:00Z"),
			Position: &inCredits, Kind: core.ViewHistoryLocal}},
	})
	writeWatchHistoryFile(
		t, baseDir, "peer-b",
		history.LocalShowWatchHistory{
			ID: "tt_shared", Title: "Shared Show",
			LastWatchedAt:   mustParseTime(t, "2020-10-05T20:00:00Z"),
			LastWatchedPath: episode,
			ViewHistory: []core.ViewHistoryEntry{{Path: episode, At: mustParseTime(t, "2020-10-05T20:00:00Z"),
				Kind: core.ViewHistoryLocal}},
		},
		history.LocalShowWatchHistory{
			ID: "tt_remote_only", Title: "Remote Show",
			LastWatchedAt:   mustParseTime(t, "2020-10-04T20:00:00Z"),
			LastWatchedPath: "/media/Remote Show/Remote Show S01E01.mkv",
			ViewHistory: []core.ViewHistoryEntry{{Path: "/media/Remote Show/Remote Show S01E01.mkv",
				At: mustParseTime(t, "2020-10-04T20:00:00Z"), Kind: core.ViewHistoryLocal}},
		},
	)

	mpvPath := filepath.Join(baseDir, "mpvHistory.log")
	t.Setenv("MPV_HISTORY_PATH", mpvPath)
	require.NoError(t, os.WriteFile(mpvPath, nil, 0o644))

	exported, err := history.ExportLocalWatchHistory(context.Background(), baseDir, "local-host", true)
	require.NoError(t, err)
	require.True(t, exported)

	// This host's file owns only its playback; peers remain in their own files.
	published := history.ReadWatchHistorySnapshot(history.GetHistoryFilePath(baseDir, "local-host"))
	require.Empty(t, published,
		"a host with no local plays must not copy peer records into its own snapshot")

	// The API still serves the union of snapshots, with no playback event involved.
	shared := storage.GetItem("tt_shared")
	require.NotNil(t, shared)
	require.NotNil(t, shared.LastWatchedAt)
	require.Equal(t, mustParseTime(t, "2020-10-05T20:00:00Z"), *shared.LastWatchedAt)
	require.NotNil(t, shared.LastWatchedPosition)
	require.Equal(t, inCredits, *shared.LastWatchedPosition)
	require.Len(t, shared.ViewHistory, 1)
	require.Equal(t, "peer-b", shared.ViewHistory[0].Hostname)
	remoteOnly := storage.GetItem("tt_remote_only")
	require.NotNil(t, remoteOnly)
	require.NotNil(t, remoteOnly.LastWatchedAt)
	require.Len(t, remoteOnly.ViewHistory, 1)
	require.Equal(t, "peer-b", remoteOnly.ViewHistory[0].Hostname)
}

// Journals written before playback moved to history/*.json still replay, but
// their playback payload is inert: accepting them keeps compaction unblocked.
func TestExportLocalWatchHistoryPairsPositionWithItsPath(t *testing.T) {
	baseDir := newTestStorage(t)

	storage.SaveItem(core.MediaItem{ID: "tt_pair", Type: core.MediaTypeTV, Title: "PairShow"})
	mpvPath := filepath.Join(baseDir, "mpvHistory.log")
	t.Setenv("MPV_HISTORY_PATH", mpvPath)

	first := "/media/PairShow/PairShow - S01E01.mkv"
	second := "/media/PairShow/PairShow - S01E02.mkv"
	require.NoError(t, os.WriteFile(mpvPath,
		[]byte("[2020-10-07 20:00:00] "+first+" | length=1400 | time=1390\n"+
			"[2020-10-07 21:00:00] "+second+"\n"), 0o644))
	_, err := history.ExportLocalWatchHistory(context.Background(), baseDir, "pair-host", true)
	require.NoError(t, err)

	data, err := os.ReadFile(history.GetHistoryFilePath(baseDir, "pair-host"))
	require.NoError(t, err)
	var snapshot history.LocalWatchHistorySnapshot
	require.NoError(t, json.Unmarshal(data, &snapshot))
	require.Len(t, snapshot.Shows, 1)
	assert.Equal(t, second, snapshot.Shows[0].LastWatchedPath)
	assert.Nil(t, snapshot.Shows[0].LastWatchedPosition,
		"the position of an earlier episode must not describe the newest file")
}

// The watcher path reads only the lines mpv appended, so a playback reaches the
// API without rescanning the whole log.
func TestExportAppendedWatchHistoryPublishesOnlyNewLines(t *testing.T) {
	baseDir := newTestStorage(t)

	storage.SaveItem(core.MediaItem{ID: "tt_appended", Type: core.MediaTypeTV, Title: "Appended Show"})
	mpvPath := filepath.Join(baseDir, "mpvHistory.log")
	t.Setenv("MPV_HISTORY_PATH", mpvPath)
	first := "/media/Appended Show/Appended Show S01E01.mkv"
	second := "/media/Appended Show/Appended Show S01E02.mkv"
	require.NoError(t, os.WriteFile(mpvPath,
		[]byte("[2020-10-01 20:00:00] "+first+" | length=1400 | time=100\n"), 0o644))

	// The first call adopts the log as it already stands.
	exported, err := history.ExportAppendedWatchHistory(context.Background(), baseDir, "append-host")
	require.NoError(t, err)
	require.True(t, exported)

	// A play logged while nothing was reading the log is picked up from the
	// appended tail alone.
	appendMpvHistoryLines(t, mpvPath,
		"[2020-10-02 21:30:00] "+second+" | length=1400 | time=1380\n")
	exported, err = history.ExportAppendedWatchHistory(context.Background(), baseDir, "append-host")
	require.NoError(t, err)
	require.True(t, exported)

	item := storage.GetItem("tt_appended")
	require.NotNil(t, item)
	require.NotNil(t, item.LastWatchedPath)
	assert.Equal(t, second, *item.LastWatchedPath)
	require.Len(t, item.ViewHistory, 2)
	assert.Equal(t, "append-host", item.ViewHistory[0].Hostname)
	require.NotNil(t, item.LastWatchedPosition)
	assert.Equal(t, 1380.0, *item.LastWatchedPosition)
	loggedAt, err := time.ParseInLocation(history.MpvLocalTimestampLayout, "2020-10-02 21:30:00", time.Local)
	require.NoError(t, err)
	require.NotNil(t, item.LastWatchedAt)
	assert.Equal(t, loggedAt.UTC(), *item.LastWatchedAt)

	// Nothing appended since means nothing to publish.
	exported, err = history.ExportAppendedWatchHistory(context.Background(), baseDir, "append-host")
	require.NoError(t, err)
	assert.False(t, exported)
}

func TestExportAppendedWatchHistoryDoesNotCopyPeerPlays(t *testing.T) {
	baseDir := newTestStorage(t)
	storage.SaveItem(core.MediaItem{ID: "tt_local_append", Type: core.MediaTypeTV, Title: "Local Append"})
	storage.SaveItem(core.MediaItem{ID: "tt_peer_append", Type: core.MediaTypeTV, Title: "Peer Append"})
	peerPath := "/media/Peer Append/Peer Append S01E02.mkv"
	peerAt := mustParseTime(t, "2020-10-02T20:00:00Z")
	writeWatchHistoryFile(t, baseDir, "host-a", history.LocalShowWatchHistory{
		ID: "tt_peer_append", Title: "Peer Append", LastWatchedAt: peerAt, LastWatchedPath: peerPath,
		ViewHistory: []core.ViewHistoryEntry{{Path: peerPath, At: peerAt, Kind: core.ViewHistoryLocal}},
	})

	mpvPath := filepath.Join(baseDir, "mpvHistory.log")
	t.Setenv("MPV_HISTORY_PATH", mpvPath)
	history.MpvLogTailState.Invalidate()
	localPath := "/media/Local Append/Local Append S01E01.mkv"
	require.NoError(t, os.WriteFile(mpvPath, []byte(
		"[2020-10-01 20:00:00] "+localPath+"\n"), 0o644))
	_, err := history.ExportAppendedWatchHistory(context.Background(), baseDir, "host-b")
	require.NoError(t, err)

	local := history.ReadWatchHistorySnapshot(history.GetHistoryFilePath(baseDir, "host-b"))
	require.Len(t, local, 1)
	assert.Equal(t, "tt_local_append", local[0].ID)
	assert.Equal(t, "host-b", local[0].ViewHistory[0].Hostname)

	peer := storage.GetItem("tt_peer_append")
	require.NotNil(t, peer)
	require.Len(t, peer.ViewHistory, 1)
	assert.Equal(t, "host-a", peer.ViewHistory[0].Hostname)
	assert.Equal(t, peerPath, peer.ViewHistory[0].Path)
}

func TestExportAppendedWatchHistoryRetriesAfterSnapshotWriteFailure(t *testing.T) {
	baseDir := newTestStorage(t)
	storage.SaveItem(core.MediaItem{ID: "tt_retry", Type: core.MediaTypeTV, Title: "Retry Show"})
	mpvPath := filepath.Join(baseDir, "mpvHistory.log")
	t.Setenv("MPV_HISTORY_PATH", mpvPath)
	history.MpvLogTailState.Invalidate()
	first := "/media/Retry Show/Retry Show S01E01.mkv"
	second := "/media/Retry Show/Retry Show S01E02.mkv"
	require.NoError(t, os.WriteFile(mpvPath, []byte("[2020-10-01 20:00:00] "+first+" | length=1400 | time=100\n"), 0o644))
	_, err := history.ExportAppendedWatchHistory(context.Background(), baseDir, "retry-host")
	require.NoError(t, err)

	path := history.GetHistoryFilePath(baseDir, "retry-host")
	backup := path + ".saved"
	require.NoError(t, os.Rename(path, backup))
	require.NoError(t, os.Mkdir(path, 0o755))
	appendMpvHistoryLines(t, mpvPath, "[2020-10-02 20:00:00] "+second+" | length=1400 | time=1200\n")
	_, err = history.ExportAppendedWatchHistory(context.Background(), baseDir, "retry-host")
	require.Error(t, err)
	require.NoError(t, os.Remove(path))
	require.NoError(t, os.Rename(backup, path))

	exported, err := history.ExportAppendedWatchHistory(context.Background(), baseDir, "retry-host")
	require.NoError(t, err)
	require.True(t, exported)
	records := history.ReadWatchHistorySnapshot(path)
	require.Len(t, records, 1)
	require.Equal(t, second, records[0].LastWatchedPath)
}

// mpv logs time=0 when it opens a file to resume it. That is a start, not a
// stop, so it must not replace the position the file stopped at.
func TestExportAppendedWatchHistoryWaitsForACompleteLine(t *testing.T) {
	baseDir := newTestStorage(t)

	storage.SaveItem(core.MediaItem{ID: "tt_partial", Type: core.MediaTypeTV, Title: "Partial Show"})
	mpvPath := filepath.Join(baseDir, "mpvHistory.log")
	t.Setenv("MPV_HISTORY_PATH", mpvPath)
	first := "/media/Partial Show/Partial Show S01E01.mkv"
	second := "/media/Partial Show/Partial Show S01E02.mkv"
	require.NoError(t, os.WriteFile(mpvPath,
		[]byte("[2020-10-01 20:00:00] "+first+" | length=1400 | time=100\n"), 0o644))
	_, err := history.ExportAppendedWatchHistory(context.Background(), baseDir, "partial-host")
	require.NoError(t, err)

	appendMpvHistoryLines(t, mpvPath,
		"[2020-10-02 21:30:00] "+second+" | length=1400 | ti")
	exported, err := history.ExportAppendedWatchHistory(context.Background(), baseDir, "partial-host")
	require.NoError(t, err)
	assert.False(t, exported, "a line still being written must not be parsed")
	item := storage.GetItem("tt_partial")
	require.NotNil(t, item)
	require.NotNil(t, item.LastWatchedPath)
	assert.Equal(t, first, *item.LastWatchedPath)

	appendMpvHistoryLines(t, mpvPath, "me=1380\n")
	exported, err = history.ExportAppendedWatchHistory(context.Background(), baseDir, "partial-host")
	require.NoError(t, err)
	require.True(t, exported)
	item = storage.GetItem("tt_partial")
	require.NotNil(t, item)
	require.NotNil(t, item.LastWatchedPath)
	assert.Equal(t, second, *item.LastWatchedPath)
	require.NotNil(t, item.LastWatchedPosition)
	assert.Equal(t, 1380.0, *item.LastWatchedPosition)
}

// SimpleHistory trims the log and replaces entries by rewriting it, so a
// shorter file means the tail cannot be trusted and the log is parsed whole.
func TestExportAppendedWatchHistoryRescansAfterTheLogIsRewritten(t *testing.T) {
	baseDir := newTestStorage(t)

	storage.SaveItem(core.MediaItem{ID: "tt_rewrite", Type: core.MediaTypeTV, Title: "Rewrite Show"})
	mpvPath := filepath.Join(baseDir, "mpvHistory.log")
	t.Setenv("MPV_HISTORY_PATH", mpvPath)
	episode := "/media/Rewrite Show/Rewrite Show S01E01.mkv"
	require.NoError(t, os.WriteFile(mpvPath, []byte(
		"[2020-10-01 20:00:00] "+episode+" | length=1400 | time=120\n"+
			"[2020-10-02 20:00:00] "+episode+" | length=1400 | time=1390\n",
	), 0o644))
	_, err := history.ExportAppendedWatchHistory(context.Background(), baseDir, "rewrite-host")
	require.NoError(t, err)

	// mpv replaces the resume entry with the real stop, leaving a shorter file.
	next := "/media/Rewrite Show/Rewrite Show S01E02.mkv"
	require.NoError(t, os.WriteFile(mpvPath,
		[]byte("[2020-10-03 20:00:00] "+next+" | length=1400 | time=1200\n"), 0o644))
	exported, err := history.ExportAppendedWatchHistory(context.Background(), baseDir, "rewrite-host")
	require.NoError(t, err)
	require.True(t, exported)

	item := storage.GetItem("tt_rewrite")
	require.NotNil(t, item)
	require.NotNil(t, item.LastWatchedPath)
	assert.Equal(t, next, *item.LastWatchedPath,
		"the rewritten log, not the stale tail, decides the newest record")
	require.NotNil(t, item.LastWatchedPosition)
	assert.Equal(t, 1200.0, *item.LastWatchedPosition)
	loggedAt, err := time.ParseInLocation(history.MpvLocalTimestampLayout, "2020-10-03 20:00:00", time.Local)
	require.NoError(t, err)
	require.NotNil(t, item.LastWatchedAt)
	assert.Equal(t, loggedAt.UTC(), *item.LastWatchedAt)
}

func TestExportAppendedWatchHistoryRescansSameSizeRewrite(t *testing.T) {
	baseDir := newTestStorage(t)
	storage.SaveItem(core.MediaItem{ID: "tt_same_size", Type: core.MediaTypeTV, Title: "Same Size Show"})
	mpvPath := filepath.Join(baseDir, "mpvHistory.log")
	t.Setenv("MPV_HISTORY_PATH", mpvPath)
	history.MpvLogTailState.Invalidate()
	one := "/media/Same Size Show/Same Size Show S01E01.mkv"
	two := "/media/Same Size Show/Same Size Show S01E02.mkv"
	line := func(path string) []byte {
		return []byte("[2020-10-01 20:00:00] " + path + " | length=1400 | time=120\n")
	}
	first := line(one)
	second := line(two)
	require.Len(t, second, len(first))
	require.NoError(t, os.WriteFile(mpvPath, first, 0o644))
	_, err := history.ExportAppendedWatchHistory(context.Background(), baseDir, "same-size-host")
	require.NoError(t, err)
	require.NoError(t, os.WriteFile(mpvPath, second, 0o644))
	exported, err := history.ExportAppendedWatchHistory(context.Background(), baseDir, "same-size-host")
	require.NoError(t, err)
	require.True(t, exported)
	records := history.ReadWatchHistorySnapshot(history.GetHistoryFilePath(baseDir, "same-size-host"))
	require.Len(t, records, 1)
	require.Equal(t, two, records[0].LastWatchedPath)
}

// mpv plays plenty of things that are not in the watchlist; those writes must
// not republish the snapshot (and so commit) for nothing.
func TestExportAppendedWatchHistorySkipsUnrelatedPlays(t *testing.T) {
	baseDir := newTestStorage(t)

	storage.SaveItem(core.MediaItem{ID: "tt_tracked", Type: core.MediaTypeTV, Title: "Tracked Show"})
	mpvPath := filepath.Join(baseDir, "mpvHistory.log")
	t.Setenv("MPV_HISTORY_PATH", mpvPath)
	require.NoError(t, os.WriteFile(mpvPath,
		[]byte("[2020-10-01 20:00:00] /media/Tracked Show/Tracked Show S01E01.mkv | time=100\n"), 0o644))
	_, err := history.ExportAppendedWatchHistory(context.Background(), baseDir, "unrelated-host")
	require.NoError(t, err)

	before, err := os.ReadFile(history.GetHistoryFilePath(baseDir, "unrelated-host"))
	require.NoError(t, err)

	appendMpvHistoryLines(t, mpvPath,
		"[2020-10-02 20:00:00] /media/Unrelated/Something Else.mkv | length=90 | time=80\n")
	exported, err := history.ExportAppendedWatchHistory(context.Background(), baseDir, "unrelated-host")
	require.NoError(t, err)
	assert.False(t, exported)

	after, err := os.ReadFile(history.GetHistoryFilePath(baseDir, "unrelated-host"))
	require.NoError(t, err)
	assert.Equal(t, before, after)
}

// The daemon reacts to the mpv log itself, so a play reaches the item without
// waiting for a poll tick and without the GUI being open.
func TestWatchMpvHistoryLogPublishesNewPlayback(t *testing.T) {
	baseDir := newTestStorage(t)

	storage.SaveItem(core.MediaItem{ID: "tt_watched", Type: core.MediaTypeTV, Title: "Watched Show"})
	mpvPath := filepath.Join(baseDir, "mpv", "mpvHistory.log")
	require.NoError(t, os.MkdirAll(filepath.Dir(mpvPath), 0o755))
	t.Setenv("MPV_HISTORY_PATH", mpvPath)
	require.NoError(t, os.WriteFile(mpvPath, nil, 0o644))

	ctx, cancel := context.WithCancel(context.Background())
	done := make(chan struct{})
	go func() {
		defer close(done)
		history.WatchMpvHistoryLog(ctx, baseDir, mpvPath)
	}()
	t.Cleanup(func() {
		cancel()
		<-done
	})

	// The watch is installed by the goroutine, so keep appending until the export
	// lands instead of racing its startup. The poll is spaced beyond the watcher's
	// quiet period, or the appends would keep the debounce from ever firing.
	line := "[2020-10-04 22:00:00] /media/Watched Show/Watched Show S02E03.mkv | length=1400 | time=700\n"
	require.Eventually(t, func() bool {
		if err := appendMpvHistoryLinesResult(mpvPath, line); err != nil {
			return false
		}
		item := storage.GetItem("tt_watched")
		return item != nil && item.LastWatchedPosition != nil && *item.LastWatchedPosition == 700
	}, 20*time.Second, time.Second, "the watcher must publish an appended stop")
}
