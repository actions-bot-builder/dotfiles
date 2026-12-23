package watcher

import (
	"fmt"
	"os"
	"path/filepath"
	"strings"
	"testing"

	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/config"
	"github.com/stretchr/testify/require"
)

func historyFileSize(t *testing.T, path string) int64 {
	t.Helper()
	info, err := os.Stat(path)
	require.NoError(t, err)
	return info.Size()
}

func deletionHistoryPath(t *testing.T, localPath string) string {
	t.Helper()
	dir := config.HistoryDir()
	require.NoError(t, os.MkdirAll(dir, 0o750))
	return filepath.Join(dir, config.GetPathID(localPath)+".deleted")
}

func TestDeletionHistoryKeepsOnlyABoundedTail(t *testing.T) {
	path := filepath.Join(t.TempDir(), "deletions.deleted")
	var content strings.Builder
	for i := 0; i < 6000; i++ {
		fmt.Fprintf(&content, "2026-01-01T00:00:00Z|shows/season-01/episode-%05d.mkv\n", i)
	}
	require.NoError(t, os.WriteFile(path, []byte(content.String()), 0o600))
	require.Greater(t, historyFileSize(t, path), int64(deletionLogKeepBytes))

	trimFileTail(path, deletionLogKeepBytes)

	require.LessOrEqual(t, historyFileSize(t, path), int64(deletionLogKeepBytes))
	data, err := readFileTail(path, deletionLogKeepBytes)
	require.NoError(t, err)
	lines := strings.Split(strings.TrimSpace(string(data)), "\n")
	require.Greater(t, len(lines), 100, "the tail must keep many recent entries")
	require.Contains(t, lines[len(lines)-1], "episode-05999.mkv")
	require.True(t, strings.HasPrefix(lines[0], "2026-01-01T00:00:00Z|shows/season-01/episode-"),
		"the first retained entry must be a whole line, got %q", lines[0])
}

// The listing refresh reads recorded deletions on every cycle, so an oversized
// file written by an older build must cost one bounded read, not a full parse.
func TestReadRecordedDeletionsBoundsOversizedHistory(t *testing.T) {
	localPath := t.TempDir()
	var content strings.Builder
	for i := 0; i < 20000; i++ {
		fmt.Fprintf(&content, "2026-01-01T00:00:00Z|shows/episode-%05d.mkv\n", i)
	}
	require.NoError(t, os.WriteFile(deletionHistoryPath(t, localPath), []byte(content.String()), 0o600))

	deletions := readRecordedDeletions(localPath)
	require.Len(t, deletions, 20)
	require.Equal(t, "shows/episode-19999.mkv", deletions[0].Path)
}

// Recording deletions is what grows the file, so it has to bound itself.
func TestParseAndStoreDeletionsTrimsItsHistory(t *testing.T) {
	localPath := t.TempDir()
	for i := 0; i < 3000; i++ {
		parseAndStoreDeletions(localPath, fmt.Sprintf("2026/12/14 10:00:00 NOTICE: shows/episode-%05d.mkv: Deleted", i))
	}

	path := deletionHistoryPath(t, localPath)
	require.LessOrEqual(t, historyFileSize(t, path), int64(deletionLogKeepBytes)+200)

	deletions := readRecordedDeletions(localPath)
	require.NotEmpty(t, deletions)
	require.Equal(t, "shows/episode-02999.mkv", deletions[0].Path)
}
