// Records sync history, deletions and bounded log tails.

package watcher

import (
	"bytes"
	"fmt"
	"io"
	"log/slog"
	"os"
	"path/filepath"
	"slices"
	"strings"
	"time"

	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/config"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/types"
	"github.com/samber/lo"
)

func logSyncResult(localPath string, result SyncResult, source, details string) {
	pathID := config.GetPathID(localPath)
	historyDir := config.HistoryDir()
	if err := os.MkdirAll(historyDir, 0o750); err != nil {
		slog.Warn("Failed to create sync history directory", "path", historyDir, "error", err)
		return
	}
	logFile := filepath.Join(historyDir, pathID+".log")

	escaped := strings.ReplaceAll(strings.ReplaceAll(details, "\n", " "), "\r", "")
	if len(escaped) > 500 {
		escaped = escaped[:500]
	}

	f, err := os.OpenFile(logFile, os.O_CREATE|os.O_APPEND|os.O_WRONLY, 0o600)
	if err != nil {
		return
	}
	if _, err := fmt.Fprintf(f, "%s,%s,%s,%s\n", time.Now().UTC().Format(time.RFC3339), result.String(), source, escaped); err != nil {
		slog.Warn("Failed to append sync history log", "path", logFile, "error", err)
	}
	if closeErr := f.Close(); closeErr != nil {
		slog.Warn("Failed to close sync history log", "path", logFile, "error", closeErr)
	}
	// The tray reads this history on every status refresh, so it keeps a bounded
	// tail instead of growing for as long as the watcher runs.
	trimFileTail(logFile, syncLogKeepBytes)
}

func parseAndStoreDeletions(localPath, logOutput string) {
	matches := deletionRE.FindAllStringSubmatch(ansiEscapeRE.ReplaceAllString(logOutput, ""), -1)
	if len(matches) == 0 {
		return
	}

	pathID := config.GetPathID(localPath)
	cacheDir := config.HistoryDir()
	if err := os.MkdirAll(cacheDir, 0o750); err != nil {
		slog.Warn("Failed to create deletion history directory", "path", cacheDir, "error", err)
		return
	}
	delFile := filepath.Join(cacheDir, pathID+".deleted")

	now := time.Now().UTC().Format(time.RFC3339)
	f, err := os.OpenFile(delFile, os.O_APPEND|os.O_CREATE|os.O_WRONLY, 0o600)
	if err != nil {
		return
	}
	for _, m := range matches {
		if len(m) <= 1 {
			continue
		}
		path := sanitizeDeletionPath(m[1])
		if path == "" {
			continue
		}
		if _, err := fmt.Fprintf(f, "%s|%s\n", now, path); err != nil {
			slog.Warn("Failed to append deletion history entry", "path", delFile, "error", err)
			break
		}
	}
	if closeErr := f.Close(); closeErr != nil {
		slog.Warn("Failed to close deletion history log", "path", delFile, "error", closeErr)
	}
	// Deletions accumulate for the life of the library, and every listing
	// refresh reads this file, so only a bounded tail is kept.
	trimFileTail(delFile, deletionLogKeepBytes)
}

const (
	// Both histories are re-read on every status/listing refresh, so each keeps a
	// bounded tail: a watcher that runs for months must not grow them forever.
	syncLogKeepBytes     = 64 * 1024
	deletionLogKeepBytes = 64 * 1024
)

// trimFileTail rewrites path to its last newline-aligned keep bytes once it grew
// past them, dropping nothing else.
func trimFileTail(path string, keep int64) {
	info, err := os.Stat(path)
	if err != nil || info.Size() <= keep {
		return
	}
	data, err := os.ReadFile(path)
	if err != nil || int64(len(data)) <= keep {
		return
	}
	tail := data[int64(len(data))-keep:]
	if idx := bytes.IndexByte(tail, '\n'); idx >= 0 {
		tail = tail[idx+1:]
	} else {
		// One line longer than the window cannot be kept whole.
		tail = nil
	}
	if err := os.WriteFile(path, tail, 0o600); err != nil {
		slog.Warn("Failed to trim history log", "path", path, "error", err)
	}
}

// readFileTail reads at most the last newline-aligned keep bytes of path, so a
// preexisting oversized file costs one bounded read instead of a full one.
func readFileTail(path string, keep int64) ([]byte, error) {
	file, err := os.Open(path)
	if err != nil {
		return nil, err
	}
	defer func() { _ = file.Close() }()
	info, err := file.Stat()
	if err != nil {
		return nil, err
	}
	if info.Size() <= keep {
		return io.ReadAll(file)
	}
	if _, err := file.Seek(info.Size()-keep, io.SeekStart); err != nil {
		return nil, err
	}
	data, err := io.ReadAll(file)
	if err != nil {
		return nil, err
	}
	if idx := bytes.IndexByte(data, '\n'); idx >= 0 {
		return data[idx+1:], nil
	}
	return nil, nil
}

// sanitizeDeletionPath removes ANSI escapes and any rclone date/time and level
// prefix from a deletion path. Older versions stored whole rclone log lines
// ("2026/09/28 21:22:06 INFO  : file.txt") in the deletion history, so this
// keeps those legacy entries usable after upgrading.
func sanitizeDeletionPath(path string) string {
	path = ansiEscapeRE.ReplaceAllString(path, "")
	path = rcloneLogPrefixRE.ReplaceAllString(strings.TrimSpace(path), "")
	return strings.TrimSpace(path)
}

// ParseDuplicates parses rclone bisync output for "Duplicate object found in source" warnings.
func ParseDuplicates(logOutput string) []string {
	return parseDuplicates(logOutput)
}

func parseDuplicates(logOutput string) []string {
	return lo.Uniq(lo.FilterMap(duplicateRE.FindAllStringSubmatch(logOutput, -1), func(match []string, _ int) (string, bool) {
		if len(match) < 2 {
			return "", false
		}
		path := strings.TrimSpace(match[1])
		return path, path != ""
	}))
}

// latestJournalLines returns up to limit non-empty lines, newest first.
func latestJournalLines(data []byte, limit int) []string {
	lines := lo.Filter(strings.Split(strings.TrimSpace(string(data)), "\n"), func(line string, _ int) bool {
		return line != ""
	})
	slices.Reverse(lines)
	return lo.Take(lines, limit)
}

func readRecordedDeletions(localPath string) []types.FileChange {
	pathID := config.GetPathID(localPath)
	delFile := filepath.Join(config.HistoryDir(), pathID+".deleted")

	data, err := readFileTail(delFile, deletionLogKeepBytes)
	if err != nil {
		return nil
	}

	lines := strings.Split(strings.TrimSpace(string(data)), "\n")
	var result []types.FileChange
	count := 0
	for i := len(lines) - 1; i >= 0 && count < 20; i-- {
		line := lines[i]
		if line == "" {
			continue
		}
		parts := strings.SplitN(line, "|", 2)
		if len(parts) < 2 {
			continue
		}
		path := sanitizeDeletionPath(parts[1])
		if path == "" {
			continue
		}
		var mt *time.Time
		if t, err := time.Parse(time.RFC3339, parts[0]); err == nil {
			utc := t.UTC()
			mt = &utc
		}
		result = append(result, types.FileChange{
			Path: path, Status: types.StatusDeleted, ModifiedTime: mt,
		})
		count++
	}
	return result
}
