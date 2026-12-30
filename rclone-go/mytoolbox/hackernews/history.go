// Maintains the rolling one-week file of story IDs already included in past digests.

package hackernews

import (
	"errors"
	"fmt"
	"log/slog"
	"os"
	"sort"
	"strconv"
	"strings"
	"time"

	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray"
)

const (
	digestHistoryFilename = "digest-history.txt"
	digestHistoryWindow   = 7 * 24 * time.Hour
)

// readDigestHistory combines timestamps from the versioned digest state with
// IDs from the simple one-per-line text cache. IDs without stored timestamps
// fall back to the history file's modification time; anything older than one
// week is discarded.
func readDigestHistory(path string, stored map[int]time.Time, now time.Time) map[int]time.Time {
	now = now.UTC()
	cutoff := now.Add(-digestHistoryWindow)
	history := make(map[int]time.Time, len(stored))
	storedIDs := make(map[int]struct{}, len(stored))
	for id, at := range stored {
		at = at.UTC()
		if id > 0 {
			storedIDs[id] = struct{}{}
		}
		if id > 0 && !at.IsZero() && !at.Before(cutoff) {
			history[id] = at
		}
	}
	if strings.TrimSpace(path) == "" {
		return history
	}
	data, err := os.ReadFile(path)
	if err != nil {
		if !errors.Is(err, os.ErrNotExist) {
			slog.Warn("Hacker News: failed to read digest history", "path", path, "error", err)
		}
		return history
	}
	fallback := now
	if meta, statErr := os.Stat(path); statErr == nil {
		fallback = meta.ModTime().UTC()
		if fallback.After(now) {
			fallback = now
		}
	}
	for _, line := range strings.Split(string(data), "\n") {
		raw := strings.TrimSpace(line)
		if raw == "" {
			continue
		}
		id, err := strconv.Atoi(raw)
		if err != nil || id <= 0 {
			continue
		}
		if _, ok := history[id]; ok {
			continue
		}
		if _, known := storedIDs[id]; known {
			// A stored timestamp that fell before the cutoff stays expired
			// even while the ID is still present in the plain-text cache.
			continue
		}
		if fallback.Before(cutoff) {
			continue
		}
		history[id] = fallback
	}
	return history
}

// writeDigestHistory stores the retained story IDs in a simple text file with
// one positive integer ID per line.
func writeDigestHistory(path string, history map[int]time.Time) error {
	if strings.TrimSpace(path) == "" {
		return nil
	}
	ids := make([]int, 0, len(history))
	for id, at := range history {
		if id > 0 && !at.IsZero() {
			ids = append(ids, id)
		}
	}
	sort.Ints(ids)
	var b strings.Builder
	for _, id := range ids {
		fmt.Fprintf(&b, "%d\n", id)
	}
	return omnitray.WriteFileAtomic(path, []byte(b.String()), 0o600)
}
