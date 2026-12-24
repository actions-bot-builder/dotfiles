package watchlist

import (
	"context"
	"encoding/json/v2"
	"os"
	"path/filepath"
	"testing"
	"time"

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	historypkg "github.com/actions-bot-builder/dotfiles/watchlistd/media/history"
	storage "github.com/actions-bot-builder/dotfiles/watchlistd/storage"
	"github.com/stretchr/testify/assert"
	"github.com/stretchr/testify/require"
)

func TestMergeLocalWatchHistoryKeepsNewestRecordAndPaths(t *testing.T) {
	ts := func(value string) time.Time {
		parsed, err := time.Parse(time.RFC3339, value)
		require.NoError(t, err)
		return parsed
	}

	previous := []historypkg.LocalShowWatchHistory{
		{ID: "tt_trimmed", Title: "Trimmed", LastWatchedAt: ts("2020-10-01T10:00:00Z"), LastWatchedPath: "/media/Trimmed/e01.mkv"},
		{ID: "tt_newer", Title: "Newer", LastWatchedAt: ts("2020-10-05T10:00:00Z"), LastWatchedPath: "/media/Newer/e02.mkv"},
		{ID: "tt_pathless", Title: "Pathless", LastWatchedAt: ts("2020-10-02T10:00:00Z")},
	}
	current := []historypkg.LocalShowWatchHistory{
		{ID: "tt_newer", Title: "Newer", LastWatchedAt: ts("2020-10-04T10:00:00Z"), LastWatchedPath: "/media/Newer/e01.mkv"},
		{ID: "tt_pathless", Title: "Pathless", LastWatchedAt: ts("2020-10-02T10:00:00Z"), LastWatchedPath: "/media/Pathless/e01.mkv"},
		{ID: "tt_fresh", Title: "Fresh", LastWatchedAt: ts("2020-10-09T10:00:00Z"), LastWatchedPath: "/media/Fresh/e01.mkv"},
	}
	inCredits, abandoned := 1433.62, 300.0
	previous[0].LastWatchedPosition = &inCredits
	current[0].LastWatchedPosition = &abandoned
	current[2].LastWatchedPosition = &inCredits

	merged := historypkg.MergeLocalWatchHistory(previous, current)
	require.Len(t, merged, 4)

	byID := make(map[string]historypkg.LocalShowWatchHistory, len(merged))
	for _, show := range merged {
		byID[show.ID] = show
	}

	// Entries missing from the trimmed log keep their last known record.
	assert.Equal(t, ts("2020-10-01T10:00:00Z"), byID["tt_trimmed"].LastWatchedAt)
	assert.Equal(t, "/media/Trimmed/e01.mkv", byID["tt_trimmed"].LastWatchedPath)
	require.NotNil(t, byID["tt_trimmed"].LastWatchedPosition)
	assert.Equal(t, 1433.62, *byID["tt_trimmed"].LastWatchedPosition,
		"a credits-scene stop must outlive the log entry it came from")

	assert.Equal(t, ts("2020-10-05T10:00:00Z"), byID["tt_newer"].LastWatchedAt)
	assert.Equal(t, "/media/Newer/e02.mkv", byID["tt_newer"].LastWatchedPath)
	assert.Nil(t, byID["tt_newer"].LastWatchedPosition,
		"the older episode's position must not describe the newer record's path")

	// A missing path is backfilled from the log for the same playback.
	assert.Equal(t, "/media/Pathless/e01.mkv", byID["tt_pathless"].LastWatchedPath)

	assert.Equal(t, "/media/Fresh/e01.mkv", byID["tt_fresh"].LastWatchedPath)

	ids := make([]string, 0, len(merged))
	for _, show := range merged {
		ids = append(ids, show.ID)
	}
	assert.Equal(t, []string{"tt_fresh", "tt_newer", "tt_pathless", "tt_trimmed"}, ids)
}

func setupMpvHistoryTest(t *testing.T, initial string) (string, string) {
	t.Helper()
	baseDir := newTestStorage(t)
	mpvPath := filepath.Join(baseDir, "mpvHistory.log")
	t.Setenv("MPV_HISTORY_PATH", mpvPath)
	require.NoError(t, os.WriteFile(mpvPath, []byte(initial), 0o644))
	return baseDir, mpvPath
}

func TestCollectLocalWatchHistoryRequiresWholeTitleWords(t *testing.T) {
	seriesK := "/mnt/example-volume/torrents/Example Series K/Example Series K S02E15.mkv"
	seriesJ := "/mnt/example-volume/torrents/Example Series J/Example Series J Ep01.mp4"
	shortTitlePath := "/mnt/example-volume/torrents/Q/Q S01E01.mkv"
	_, mpvPath := setupMpvHistoryTest(t, "[2020-10-01 20:00:00] "+shortTitlePath+"\n[2020-10-02 20:00:00] "+seriesJ+"\n[2020-10-03 20:00:00] "+seriesK+"\n")
	storage.SaveItem(core.MediaItem{ID: "tt_short_title", Type: core.MediaTypeTV, Title: "Q"})
	storage.SaveItem(core.MediaItem{ID: "tt_unrelated_series", Type: core.MediaTypeTV, Title: "Unrelated Series"})
	storage.SaveItem(core.MediaItem{ID: "tt_example_series_j", Type: core.MediaTypeTV, Title: "Example Series J"})
	storage.SaveItem(core.MediaItem{ID: "tt_series_k", Type: core.MediaTypeTV, Title: "Example Series K"})

	shows, err := historypkg.CollectLocalWatchHistory(context.Background(), mpvPath)
	require.NoError(t, err)
	paths := make(map[string]string, len(shows))
	for _, show := range shows {
		paths[show.ID] = show.LastWatchedPath
	}
	assert.Equal(t, shortTitlePath, paths["tt_short_title"])
	assert.Equal(t, seriesJ, paths["tt_example_series_j"])
	assert.Equal(t, seriesK, paths["tt_series_k"])
	assert.NotContains(t, paths, "tt_unrelated_series", "Example Series J is not the unrelated series")
}

func TestMergeLocalWatchHistoryDropsPathsTheMatcherRejects(t *testing.T) {
	ts := func(value string) time.Time {
		parsed, err := time.Parse(time.RFC3339, value)
		require.NoError(t, err)
		return parsed
	}

	// written by an older matcher from substring matches the log no longer
	// justifies: the log was trimmed, so nothing in "current" replaces them
	previous := []historypkg.LocalShowWatchHistory{
		{ID: "tt_short_mismatch", Title: "Q", LastWatchedAt: ts("2020-10-07T20:03:09Z"), LastWatchedPath: "/media/Example Series K/Example Series K special.mkv"},
		{ID: "tt_unrelated_series", Title: "Unrelated Series", LastWatchedAt: ts("2020-10-24T20:36:17Z"), LastWatchedPath: "/media/Example Series J/Example Series J Ep01.mp4"},
		{ID: "tt_example_series_j", Title: "Example Series J", LastWatchedAt: ts("2020-10-24T20:36:17Z"), LastWatchedPath: "/media/Example Series J/Example Series J Ep01.mp4"},
		{ID: "tt_short_valid", Title: "Q", LastWatchedAt: ts("2020-10-01T20:00:00Z"), LastWatchedPath: "/media/Q/Q S01E01.mkv"},
	}

	merged := historypkg.MergeLocalWatchHistory(previous, nil)
	require.Len(t, merged, 2)

	byID := make(map[string]historypkg.LocalShowWatchHistory, len(merged))
	for _, show := range merged {
		byID[show.ID] = show
	}
	assert.NotContains(t, byID, "tt_short_mismatch")
	assert.NotContains(t, byID, "tt_unrelated_series")
	assert.Equal(t, "/media/Example Series J/Example Series J Ep01.mp4", byID["tt_example_series_j"].LastWatchedPath)
	assert.Equal(t, "/media/Q/Q S01E01.mkv", byID["tt_short_valid"].LastWatchedPath)
}

// A player that names its item explicitly makes the path authoritative even when
// the file name does not resemble the title. A newer record for that same file
// from a heuristically matching host must not drop the flag: the next merge
// would then reject the path and erase the playback everywhere.
func TestMergeLocalWatchHistoryKeepsReportedTrustForTheSamePath(t *testing.T) {
	reportedPath := "/media/0497-6ab12f9c.mkv"
	previous := []historypkg.LocalShowWatchHistory{{
		ID: "tt_reported", Title: "Reported Show",
		LastWatchedAt:   mustParseTime(t, "2020-10-01T20:00:00Z"),
		LastWatchedPath: reportedPath, Reported: true,
	}}
	current := []historypkg.LocalShowWatchHistory{{
		ID: "tt_reported", Title: "Reported Show",
		LastWatchedAt:   mustParseTime(t, "2020-10-02T20:00:00Z"),
		LastWatchedPath: reportedPath,
	}}
	require.False(t, historypkg.PathMatchesTitle(reportedPath, "Reported Show"),
		"the fixture only means something while the path does not resemble the title")

	merged := historypkg.MergeLocalWatchHistory(previous, current)
	require.Len(t, merged, 1)
	require.True(t, merged[0].Reported, "the same path stays trusted after a newer merge")
	require.Equal(t, mustParseTime(t, "2020-10-02T20:00:00Z"), merged[0].LastWatchedAt)

	// Losing the flag would make the following merge drop the record for good.
	require.Len(t, historypkg.MergeLocalWatchHistory(merged, nil), 1)
}

// history/*.json is the single source of truth for playback: the item serves
// the newest record from the history files without any playback event.
func TestMergeLocalWatchHistoryKeepsPositionForTheSamePath(t *testing.T) {
	sameFile := "/media/Keep/Keep Show S01E01.mkv"
	otherFile := "/media/Keep/Keep Show S01E02.mkv"
	inCredits := 1200.0

	previous := []historypkg.LocalShowWatchHistory{
		{
			ID: "tt_same", Title: "Keep Show", LastWatchedAt: mustParseTime(t, "2020-10-01T20:00:00Z"),
			LastWatchedPath: sameFile, LastWatchedPosition: &inCredits,
		},
		{
			ID: "tt_other", Title: "Keep Show", LastWatchedAt: mustParseTime(t, "2020-10-01T20:00:00Z"),
			LastWatchedPath: sameFile, LastWatchedPosition: &inCredits,
		},
	}
	current := []historypkg.LocalShowWatchHistory{
		{
			ID: "tt_same", Title: "Keep Show", LastWatchedAt: mustParseTime(t, "2020-10-02T20:00:00Z"),
			LastWatchedPath: sameFile,
		},
		{
			ID: "tt_other", Title: "Keep Show", LastWatchedAt: mustParseTime(t, "2020-10-02T20:00:00Z"),
			LastWatchedPath: otherFile,
		},
	}

	merged := historypkg.MergeLocalWatchHistory(previous, current)
	require.Len(t, merged, 2)
	byID := make(map[string]historypkg.LocalShowWatchHistory, len(merged))
	for _, show := range merged {
		byID[show.ID] = show
	}

	kept := byID["tt_same"]
	require.Equal(t, mustParseTime(t, "2020-10-02T20:00:00Z"), kept.LastWatchedAt)
	require.Equal(t, sameFile, kept.LastWatchedPath)
	require.NotNil(t, kept.LastWatchedPosition,
		"a newer record for the same file must not forget where playback stopped")
	require.Equal(t, inCredits, *kept.LastWatchedPosition)

	dropped := byID["tt_other"]
	require.Equal(t, otherFile, dropped.LastWatchedPath)
	require.Nil(t, dropped.LastWatchedPosition,
		"the position of an earlier file must not describe the newest file")
}

func TestMergeLocalWatchHistoryDoesNotCombineDifferentTorrentFilesWithCollidingPaths(t *testing.T) {
	path := "Show S01E01.mkv"
	olderPosition, newerPosition := 1200.0, 20.0
	olderAt := mustParseTime(t, "2020-10-01T20:00:00Z")
	newerAt := mustParseTime(t, "2020-10-02T20:00:00Z")

	t.Run("different hashes", func(t *testing.T) {
		merged := historypkg.MergeWatchHistoryRecord(
			historypkg.LocalShowWatchHistory{ID: "tt_torrent", TorrentLastWatchedAt: olderAt,
				TorrentLastWatchedPath: path, TorrentLastWatchedPosition: &olderPosition,
				TorrentLastWatchedHash: ptr("hash-one"), TorrentLastWatchedFileID: ptr(int64(1))},
			historypkg.LocalShowWatchHistory{ID: "tt_torrent", TorrentLastWatchedAt: newerAt,
				TorrentLastWatchedPath: path, TorrentLastWatchedPosition: &newerPosition,
				TorrentLastWatchedHash: ptr("hash-two"), TorrentLastWatchedFileID: ptr(int64(1))})
		require.Equal(t, &newerPosition, merged.TorrentLastWatchedPosition)
		require.Equal(t, "hash-two", *merged.TorrentLastWatchedHash)
	})

	t.Run("different file ids in the same torrent", func(t *testing.T) {
		merged := historypkg.MergeWatchHistoryRecord(
			historypkg.LocalShowWatchHistory{ID: "tt_torrent", TorrentLastWatchedAt: olderAt,
				TorrentLastWatchedPath: path, TorrentLastWatchedPosition: &olderPosition,
				TorrentLastWatchedHash: ptr("same-hash"), TorrentLastWatchedFileID: ptr(int64(1))},
			historypkg.LocalShowWatchHistory{ID: "tt_torrent", TorrentLastWatchedAt: newerAt,
				TorrentLastWatchedPath: path, TorrentLastWatchedPosition: &newerPosition,
				TorrentLastWatchedHash: ptr("same-hash"), TorrentLastWatchedFileID: ptr(int64(2))})
		require.Equal(t, &newerPosition, merged.TorrentLastWatchedPosition)
		require.Equal(t, int64(2), *merged.TorrentLastWatchedFileID)
	})
}

func TestCollectLocalWatchHistoryKeepsPositionWhenNewerEntryHasNoStop(t *testing.T) {
	baseDir := newTestStorage(t)

	storage.SaveItem(core.MediaItem{ID: "tt_keep", Type: core.MediaTypeTV, Title: "Keep Show"})

	episode := "/media/Keep/Keep Show S01E01.mkv"
	mpvPath := filepath.Join(baseDir, "mpvHistory.log")
	require.NoError(t, os.WriteFile(mpvPath, []byte(
		"[2020-10-01 20:00:00] "+episode+" | length=1400 | time=120\n"+
			"[2020-10-02 20:00:00] "+episode+"\n",
	), 0o644))

	shows, err := historypkg.CollectLocalWatchHistory(context.Background(), mpvPath)
	require.NoError(t, err)
	require.Len(t, shows, 1)
	loggedAt, err := time.ParseInLocation(historypkg.MpvLocalTimestampLayout, "2020-10-02 20:00:00", time.Local)
	require.NoError(t, err)
	require.Equal(t, loggedAt.UTC(), shows[0].LastWatchedAt)
	require.NotNil(t, shows[0].LastWatchedPosition)
	require.Equal(t, 120.0, *shows[0].LastWatchedPosition)

	// A newer stop for that same file still wins over the older one.
	require.NoError(t, os.WriteFile(mpvPath, []byte(
		"[2020-10-01 20:00:00] "+episode+" | length=1400 | time=120\n"+
			"[2020-10-02 20:00:00] "+episode+"\n"+
			"[2020-10-03 20:00:00] "+episode+" | length=1400 | time=900\n",
	), 0o644))
	shows, err = historypkg.CollectLocalWatchHistory(context.Background(), mpvPath)
	require.NoError(t, err)
	require.Len(t, shows, 1)
	require.Equal(t, 900.0, *shows[0].LastWatchedPosition)
}

// A host only needs to read the history directory: playback recorded on a peer
// that synced its snapshot wins when it is newer, and is republished here.
func writeWatchHistoryFile(t *testing.T, baseDir, hostname string, shows ...historypkg.LocalShowWatchHistory) {
	t.Helper()
	require.NoError(t, os.MkdirAll(historypkg.GetHistoryDir(baseDir), 0o755))
	data, err := core.MarshalIndent(
		historypkg.LocalWatchHistorySnapshot{Hostname: hostname, ExportedAt: time.Now().UTC(), Shows: shows},
		json.Deterministic(true),
	)
	require.NoError(t, err)
	require.NoError(t, os.WriteFile(historypkg.GetHistoryFilePath(baseDir, hostname), append(data, '\n'), 0o644))
}

func appendMpvHistoryLines(t *testing.T, path string, lines string) {
	t.Helper()
	require.NoError(t, appendMpvHistoryLinesResult(path, lines))
}

// Plain error rather than t.Fatal: a readiness poll runs it on another goroutine.
func appendMpvHistoryLinesResult(path string, lines string) error {
	file, err := os.OpenFile(path, os.O_APPEND|os.O_WRONLY, 0o644)
	if err != nil {
		return err
	}
	if _, err := file.WriteString(lines); err != nil {
		_ = file.Close()
		return err
	}
	return file.Close()
}

func TestCollectLocalWatchHistoryUpdatesPositionForSameSecond(t *testing.T) {
	baseDir := newTestStorage(t)

	storage.SaveItem(core.MediaItem{ID: "tt_same_sec", Type: core.MediaTypeTV, Title: "Same Sec"})

	mpvPath := filepath.Join(baseDir, "mpvHistory.log")
	require.NoError(t, os.WriteFile(mpvPath, []byte(
		"[2020-10-01 20:00:00] /media/Same Sec/S01E01.mkv | length=1400 | time=600\n"+
			"[2020-10-01 20:00:00] /media/Same Sec/S01E01.mkv | length=1400 | time=1400\n",
	), 0o644))

	shows, err := historypkg.CollectLocalWatchHistory(context.Background(), mpvPath)
	require.NoError(t, err)

	require.Len(t, shows, 1)
	require.Equal(t, "tt_same_sec", shows[0].ID)
	require.NotNil(t, shows[0].LastWatchedPosition)
	require.Equal(t, 1400.0, *shows[0].LastWatchedPosition)
}

// A history file outlives the matcher that wrote it: these two paths were
// recorded by substring matching ("Q" inside a download token, "Film" inside
// an unrelated filename) and the shows must not read as watched until a fresh
// export rewrites the file.
func TestApplyWatchHistoryIgnoresStaleMismatchedPaths(t *testing.T) {
	at := mustParseTime(t, "2020-06-19T23:46:36Z")
	torrentID := "/mnt/example-volume/downloads/clipQbittorrent_0001.mp4"
	filmDownload := "/mnt/example-volume/downloads/Unrelated.Filmstrip.1080p.mkv"

	state := core.WatchlistState{Items: map[string]core.MediaItem{
		"tt_short_title": {ID: "tt_short_title", Type: core.MediaTypeTV, Title: "Q"},
		"tt_short_valid": {ID: "tt_short_valid", Type: core.MediaTypeTV, Title: "Q"},
		"tt_film":        {ID: "tt_film", Type: core.MediaTypeMovie, Title: "Film"},
		"tt_film_folder": {ID: "tt_film_folder", Type: core.MediaTypeMovie, Title: "Film", LocalPath: "/mnt/example-volume/media/Film"},
		"tt_untitled":    {ID: "tt_untitled", Type: core.MediaTypeTV},
		"tt_reported":    {ID: "tt_reported", Type: core.MediaTypeTV, Title: "Named Show"},
	}}
	play := func(path, kind string) core.ViewHistoryEntry {
		return core.ViewHistoryEntry{Path: path, At: at, Kind: kind}
	}
	history := map[string]historypkg.LocalShowWatchHistory{
		"tt_short_title": {
			ID: "tt_short_title", Title: "Q", LastWatchedAt: at, LastWatchedPath: torrentID,
			// The same wrong path the menu must not offer as a play.
			ViewHistory: []core.ViewHistoryEntry{play(torrentID, core.ViewHistoryLocal)},
		},
		"tt_short_valid": {
			ID: "tt_short_valid", Title: "Q", LastWatchedAt: at,
			LastWatchedPath: "/media/Q/Q S01E01.mkv",
			ViewHistory: []core.ViewHistoryEntry{
				play("/media/Q/Q S01E01.mkv", core.ViewHistoryLocal),
				play("/media/unsorted/random clip.mp4", core.ViewHistoryLocal),
				{Path: "Season 1/Q S01E03.mkv", At: at, Kind: core.ViewHistoryTorrent},
			},
		},
		"tt_film": {
			ID: "tt_film", Title: "Film", LastWatchedAt: at, LastWatchedPath: filmDownload,
		},
		"tt_film_folder": {
			ID: "tt_film_folder", Title: "Film", LastWatchedAt: at,
			LastWatchedPath: "/mnt/example-volume/media/Film/clip-01.46.38.mp4",
		},
		// No title means there is nothing to validate against; keep the record.
		"tt_untitled": {
			ID: "tt_untitled", LastWatchedAt: at,
			LastWatchedPath: "/mnt/example-volume/media/random.mp4",
			ViewHistory:     []core.ViewHistoryEntry{play("/mnt/example-volume/media/random.mp4", core.ViewHistoryLocal)},
		},
		// The player named this item; its unrelated file name is authoritative.
		"tt_reported": {
			ID: "tt_reported", Title: "Named Show", LastWatchedAt: at,
			LastWatchedPath: "/media/whatever/[Subs] unrelated episode.mkv", Reported: true,
			ViewHistory: []core.ViewHistoryEntry{
				play("/media/whatever/[Subs] unrelated episode.mkv", core.ViewHistoryLocal),
			},
		},
	}

	historypkg.ApplyWatchHistoryToState(&state, history)

	require.Nil(t, state.Items["tt_short_title"].LastWatchedAt, "a token substring is not the short title Q")
	require.Nil(t, state.Items["tt_short_title"].LastWatchedPath)
	require.Nil(t, state.Items["tt_film"].LastWatchedAt, "a filename substring is not the movie Film")
	require.Nil(t, state.Items["tt_film"].LastWatchedPath)

	require.NotNil(t, state.Items["tt_short_valid"].LastWatchedPath)
	require.Equal(t, "/media/Q/Q S01E01.mkv", *state.Items["tt_short_valid"].LastWatchedPath)

	// The tracked folder owns everything under it, however the file is named.
	require.NotNil(t, state.Items["tt_film_folder"].LastWatchedPath)
	require.Equal(t,
		"/mnt/example-volume/media/Film/clip-01.46.38.mp4",
		*state.Items["tt_film_folder"].LastWatchedPath)
	require.NotNil(t, state.Items["tt_film_folder"].LastWatchedAt)

	require.NotNil(t, state.Items["tt_untitled"].LastWatchedAt)
	require.NotNil(t, state.Items["tt_untitled"].LastWatchedPath)

	require.NotNil(t, state.Items["tt_reported"].LastWatchedAt)
	require.Equal(t, "/media/whatever/[Subs] unrelated episode.mkv",
		*state.Items["tt_reported"].LastWatchedPath)

	// The menu must not offer a play the item-level validation rejected.
	require.Empty(t, state.Items["tt_short_title"].ViewHistory)
	require.Len(t, state.Items["tt_short_valid"].ViewHistory, 2,
		"a matching path and a torrent entry stay")
	require.Equal(t, "/media/Q/Q S01E01.mkv", state.Items["tt_short_valid"].ViewHistory[0].Path)
	require.Equal(t, core.ViewHistoryTorrent, state.Items["tt_short_valid"].ViewHistory[1].Kind)
	require.Len(t, state.Items["tt_untitled"].ViewHistory, 1)
	require.Len(t, state.Items["tt_reported"].ViewHistory, 1)
}
