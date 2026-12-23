// View-history entries and snapshot trimming helpers.

package watchlist

import (
	"sort"
	"strings"
	"time"
)

// maxViewHistory bounds what a snapshot stores; the menu shows the newest five.
const maxViewHistory = 20

const (
	ViewHistoryLocal   = "local"
	ViewHistoryTorrent = "torrent"
)

// ViewHistoryEntry is one play, kept beside the last-watched fields so the UI can
// reopen it. Kind tells a local file from a torrent stream; Hostname identifies
// the machine that recorded the play.
type ViewHistoryEntry struct {
	Path     string    `json:"path"`
	At       time.Time `json:"at,omitzero"`
	Position *float64  `json:"position,omitempty"`
	Kind     string    `json:"kind,omitempty"`
	Hostname string    `json:"hostname,omitempty"`
	Source   *string   `json:"source,omitempty"`
	Hash     *string   `json:"hash,omitempty"`
	FileID   *int64    `json:"file_id,omitempty"`
}

// addViewHistory inserts or refreshes the entry for its path and keeps the list
// newest first. A later stop on the same file keeps the furthest position and
// any torrent identity the earlier report carried.
func addViewHistory(entries []ViewHistoryEntry, entry ViewHistoryEntry) []ViewHistoryEntry {
	entry.Path = strings.TrimSpace(entry.Path)
	if entry.Path == "" || entry.At.IsZero() {
		return entries
	}
	merged := make([]ViewHistoryEntry, 0, len(entries)+1)
	for _, existing := range entries {
		if existing.Path != entry.Path {
			merged = append(merged, existing)
			continue
		}
		// The same file seen again: keep the furthest stop and any identity the
		// earlier report carried.
		if existing.At.After(entry.At) {
			entry.At = existing.At
			entry.Hostname = existing.Hostname
		} else if entry.Hostname == "" {
			entry.Hostname = existing.Hostname
		}
		entry.Position = furthestPosition(entry.Position, existing.Position)
		if entry.Source == nil {
			entry.Source = existing.Source
		}
		if entry.Hash == nil {
			entry.Hash = existing.Hash
		}
		if entry.FileID == nil {
			entry.FileID = existing.FileID
		}
		if entry.Kind == "" {
			entry.Kind = existing.Kind
		}
	}
	merged = append(merged, entry)
	sort.SliceStable(merged, func(i, j int) bool { return merged[i].At.After(merged[j].At) })
	if len(merged) > maxViewHistory {
		merged = merged[:maxViewHistory]
	}
	return merged
}

// mergeViewHistory unions two lists by path, newest timestamp winning, so hosts
// that saw the same file keep one row.
func mergeViewHistory(left, right []ViewHistoryEntry) []ViewHistoryEntry {
	merged := make([]ViewHistoryEntry, 0, len(left)+len(right))
	for _, entry := range left {
		merged = addViewHistory(merged, entry)
	}
	for _, entry := range right {
		merged = addViewHistory(merged, entry)
	}
	return merged
}

// ignoreTimes treats a bare timestamp refresh as unchanged, so the snapshot is
// not rewritten (and committed) for a later stop on the same file.
func viewHistoryEqual(left, right []ViewHistoryEntry, ignoreTimes bool) bool {
	if len(left) != len(right) {
		return false
	}
	for i := range left {
		if left[i].Path != right[i].Path ||
			(!ignoreTimes && !left[i].At.Equal(right[i].At)) ||
			!sameOptional(left[i].Position, right[i].Position) ||
			left[i].Kind != right[i].Kind ||
			left[i].Hostname != right[i].Hostname ||
			!sameOptional(left[i].Source, right[i].Source) ||
			!sameOptional(left[i].Hash, right[i].Hash) ||
			!sameOptional(left[i].FileID, right[i].FileID) {
			return false
		}
	}
	return true
}

func assignWatchHistoryHostname(shows []LocalShowWatchHistory, hostname string) []LocalShowWatchHistory {
	hostname = strings.TrimSpace(hostname)
	for i := range shows {
		if len(shows[i].ViewHistory) == 0 {
			continue
		}
		shows[i].ViewHistory = cloneViewHistory(shows[i].ViewHistory)
		for j := range shows[i].ViewHistory {
			if shows[i].ViewHistory[j].Hostname == "" {
				shows[i].ViewHistory[j].Hostname = hostname
			}
		}
	}
	return shows
}

func cloneViewHistory(entries []ViewHistoryEntry) []ViewHistoryEntry {
	if entries == nil {
		return nil
	}
	cloned := make([]ViewHistoryEntry, len(entries))
	for i, entry := range entries {
		cloned[i] = entry
		cloned[i].Position = clonePointer(entry.Position)
		cloned[i].Source = clonePointer(entry.Source)
		cloned[i].Hash = clonePointer(entry.Hash)
		cloned[i].FileID = clonePointer(entry.FileID)
	}
	return cloned
}
