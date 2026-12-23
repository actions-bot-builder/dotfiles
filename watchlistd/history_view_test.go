package watchlist

import (
	"context"
	"encoding/json/v2"
	"fmt"
	"os"
	"path/filepath"
	"testing"
	"time"

	"github.com/stretchr/testify/assert"
	"github.com/stretchr/testify/require"
)

func TestAPIViewHistoryIncludesRecordingHostname(t *testing.T) {
	history := apiViewHistory([]ViewHistoryEntry{{
		Path: "/media/Peer Show/Peer Show S01E01.mkv",
		At:   mustParseTime(t, "2020-10-01T10:00:00Z"), Kind: ViewHistoryLocal,
		Hostname: "host-a",
	}})
	require.NotNil(t, history)
	data, err := json.Marshal(history)
	require.NoError(t, err)
	assert.JSONEq(t, `[{"path":"/media/Peer Show/Peer Show S01E01.mkv","at":"2020-10-01T10:00:00Z","kind":"local","hostname":"host-a"}]`, string(data))
}

// A report that resumes a torrent stream must leave a row the menu can reopen,
// with the identity that makes resuming possible.
func TestPlaybackReportAppendsResumableViewHistory(t *testing.T) {
	baseDir := newTestStorage(t)
	SaveItem(MediaItem{ID: "tt_view", Type: MediaTypeTV, Title: "View Show"})
	SaveItem(MediaItem{ID: "tt_peer_view", Type: MediaTypeTV, Title: "Peer View"})
	peerPath := "/media/Peer View/Peer View S01E01.mkv"
	peerAt := mustParseTime(t, "2020-10-01T10:00:00Z")
	// The peer fixture must name a different machine: on a host actually
	// named "host-a" it would be this host's own snapshot, whose
	// records the merge rightly keeps beside the new play.
	hostname, err := os.Hostname()
	require.NoError(t, err)
	peerHost := "host-a"
	if peerHost == hostname {
		peerHost = "host-b"
	}
	writeWatchHistoryFile(t, baseDir, peerHost, LocalShowWatchHistory{
		ID: "tt_peer_view", Title: "Peer View", LastWatchedAt: peerAt, LastWatchedPath: peerPath,
		ViewHistory: []ViewHistoryEntry{{Path: peerPath, At: peerAt, Kind: ViewHistoryLocal}},
	})
	hash := "b98d052627028ea200963d5cb90b74c4d4cb22b2"
	stream := "http://127.0.0.1:8787/api/torrents/" + hash + "/stream/3/Show.S02E03.mkv"

	_, err = RecordPlaybackReport(context.Background(), baseDir, PlaybackReport{
		Path: stream, Position: 42, Event: playbackEventStop, ItemID: "tt_view",
	})
	require.NoError(t, err)

	item := GetItem("tt_view")
	require.NotNil(t, item)
	require.Len(t, item.ViewHistory, 1)
	entry := item.ViewHistory[0]
	assert.Equal(t, "Show.S02E03.mkv", entry.Path)
	assert.Equal(t, ViewHistoryTorrent, entry.Kind)
	assert.Equal(t, hostname, entry.Hostname)
	assert.Equal(t, hash, *entry.Hash)
	assert.Equal(t, int64(3), *entry.FileID)
	require.NotNil(t, entry.Position)
	assert.Equal(t, 42.0, *entry.Position)

	local := readWatchHistorySnapshot(GetHistoryFilePath(baseDir, hostname))
	require.Len(t, local, 1)
	assert.Equal(t, "tt_view", local[0].ID,
		"recording a local play must not copy the peer's snapshot into this host's file")
	peer := GetItem("tt_peer_view")
	require.NotNil(t, peer)
	require.Len(t, peer.ViewHistory, 1)
	assert.Equal(t, peerHost, peer.ViewHistory[0].Hostname)
}

// Every log line is a viewing, newest first, and one file seen twice keeps a
// single row with the furthest stop.
func TestMpvLogScanCollectsViewHistoryNewestFirst(t *testing.T) {
	baseDir := newTestStorage(t)
	SaveItem(MediaItem{ID: "tt_view_log", Type: MediaTypeTV, Title: "View Log"})

	mpvPath := filepath.Join(baseDir, "mpvHistory.log")
	t.Setenv("MPV_HISTORY_PATH", mpvPath)
	lines := ""
	for episode := 1; episode <= 3; episode++ {
		lines += fmt.Sprintf("[2020-12-0%d 10:00:00] /media/View Log/View Log S01E0%d.mkv | "+
			"length=1400 | time=%d\n", episode, episode, episode*100)
	}
	// The last episode was stopped further in than the first stop logged for it.
	lines += "[2020-12-04 10:00:00] /media/View Log/View Log S01E03.mkv | " +
		"length=1400 | time=900\n"
	require.NoError(t, os.WriteFile(mpvPath, []byte(lines), 0o644))

	_, err := ExportLocalWatchHistory(context.Background(), baseDir, "view-host", true)
	require.NoError(t, err)

	item := GetItem("tt_view_log")
	require.NotNil(t, item)
	require.Len(t, item.ViewHistory, 3)
	assert.Equal(t, "/media/View Log/View Log S01E03.mkv", item.ViewHistory[0].Path)
	require.NotNil(t, item.ViewHistory[0].Position)
	assert.Equal(t, 900.0, *item.ViewHistory[0].Position)
	assert.Equal(t, "/media/View Log/View Log S01E02.mkv", item.ViewHistory[1].Path)
	assert.Equal(t, "/media/View Log/View Log S01E01.mkv", item.ViewHistory[2].Path)
	assert.Equal(t, ViewHistoryLocal, item.ViewHistory[2].Kind)
}

// Hosts that saw the same file share one row; the newest stop names it.
func TestViewHistoryMergesByPathAcrossHosts(t *testing.T) {
	older := time.Date(2026, 12, 1, 10, 0, 0, 0, time.UTC)
	newer := older.Add(2 * time.Hour)
	positionA, positionB := 10.0, 50.0

	merged := mergeViewHistory(
		[]ViewHistoryEntry{{Path: "/media/a.mkv", At: older, Position: &positionA, Hostname: "host-a"}},
		[]ViewHistoryEntry{{Path: "/media/a.mkv", At: newer, Position: &positionB, Hostname: "host-b"},
			{Path: "/media/b.mkv", At: newer}},
	)

	require.Len(t, merged, 2)
	assert.Equal(t, "/media/a.mkv", merged[0].Path)
	assert.True(t, merged[0].At.Equal(newer))
	require.NotNil(t, merged[0].Position)
	assert.Equal(t, positionB, *merged[0].Position)
	assert.Equal(t, "host-b", merged[0].Hostname,
		"the newest play owns the host attribution for a repeated path")
}

func TestMergedWatchHistoryAttributesLegacyPlaysToTheirSnapshotHost(t *testing.T) {
	baseDir := newTestStorage(t)
	at := mustParseTime(t, "2020-12-01T10:00:00Z")
	writeWatchHistoryFile(t, baseDir, "host-b", LocalShowWatchHistory{
		ID: "tt_owner", Title: "Owner Show", LastWatchedAt: at,
		LastWatchedPath: "/media/Owner Show/Owner Show S01E01.mkv",
		ViewHistory:     []ViewHistoryEntry{{Path: "/media/Owner Show/Owner Show S01E01.mkv", At: at, Kind: ViewHistoryLocal}},
	})
	writeWatchHistoryFile(t, baseDir, "host-a", LocalShowWatchHistory{
		ID: "tt_owner", Title: "Owner Show", LastWatchedAt: at,
		LastWatchedPath: "/media/Owner Show/Owner Show S01E01.mkv",
		ViewHistory:     []ViewHistoryEntry{{Path: "/media/Owner Show/Owner Show S01E01.mkv", At: at, Kind: ViewHistoryLocal}},
	})

	merged := MergedWatchHistory(baseDir)
	require.Contains(t, merged, "tt_owner")
	require.Len(t, merged["tt_owner"].ViewHistory, 1)
	assert.Equal(t, "host-b", merged["tt_owner"].ViewHistory[0].Hostname,
		"equal legacy entries are attributed to the last snapshot in stable host order")
}

// The store keeps the newest twenty, so the menu always has its five.
func TestViewHistoryCapsAtTwenty(t *testing.T) {
	start := time.Date(2026, 12, 1, 0, 0, 0, 0, time.UTC)
	entries := make([]ViewHistoryEntry, 0, 25)
	for i := 0; i < 25; i++ {
		entries = addViewHistory(entries, ViewHistoryEntry{
			Path: fmt.Sprintf("/media/e%02d.mkv", i), At: start.Add(time.Duration(i) * time.Minute),
		})
	}
	require.Len(t, entries, maxViewHistory)
	assert.Equal(t, "/media/e24.mkv", entries[0].Path)
	assert.Equal(t, "/media/e05.mkv", entries[maxViewHistory-1].Path)
}

// The hostname is what lets the UI reopen a peer's play, so a row that only
// changed host must count as a change: reporting it equal lets the snapshot write
// skip the file and the new attribution never reaches the other host.
func TestViewHistoryEqualTreatsHostnameAsAChange(t *testing.T) {
	at := mustParseTime(t, "2020-10-01T10:00:00Z")
	peer := []ViewHistoryEntry{{Path: "/media/Show/Show S01E01.mkv", At: at,
		Kind: ViewHistoryLocal, Hostname: "host-a"}}
	rehosted := cloneViewHistory(peer)
	rehosted[0].Hostname = "host-b"

	assert.False(t, viewHistoryEqual(peer, rehosted, false))
	assert.False(t, viewHistoryEqual(peer, rehosted, true),
		"ignoring time refreshes must not hide an attribution change")
	assert.True(t, viewHistoryEqual(peer, cloneViewHistory(peer), false))

	// `ignoreTimes` covers exactly the timestamp refresh on the same file.
	refreshed := cloneViewHistory(peer)
	refreshed[0].At = at.Add(time.Hour)
	assert.True(t, viewHistoryEqual(peer, refreshed, true))
	assert.False(t, viewHistoryEqual(peer, refreshed, false))
}
