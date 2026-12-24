// Merges every host's history snapshot into one view.

package history

import (
	"errors"
	"fmt"
	"os"

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"

	pathpkg "path"
	"path/filepath"
	"slices"
	"strings"
	"time"

	"github.com/actions-bot-builder/dotfiles/watchlistd/mediamatch"
)

func MergedWatchHistory(baseDir string) map[string]LocalShowWatchHistory {
	if strings.TrimSpace(baseDir) == "" {
		baseDir = core.GetBaseDir()
	}
	entries, err := os.ReadDir(GetHistoryDir(baseDir))
	if err != nil {
		return map[string]LocalShowWatchHistory{}
	}
	names := make([]string, 0, len(entries))
	for _, entry := range entries {
		if entry.IsDir() || !strings.HasSuffix(entry.Name(), ".json") {
			continue
		}
		names = append(names, entry.Name())
	}
	slices.Sort(names)

	merged := make(map[string]LocalShowWatchHistory, len(names))
	for _, name := range names {
		snapshot, err := readWatchHistorySnapshotFile(filepath.Join(GetHistoryDir(baseDir), name))
		if err != nil {
			continue
		}
		hostname := strings.TrimSuffix(name, ".json")
		for _, show := range assignWatchHistoryHostname(snapshot.Shows, hostname) {
			if show.LastWatchedAt.IsZero() && show.TorrentLastWatchedAt.IsZero() {
				continue
			}
			id := core.CleanID(show.ID)
			if id == "" {
				continue
			}
			show.ID = id
			if existing, exists := merged[id]; exists {
				merged[id] = MergeWatchHistoryRecord(existing, show)
				continue
			}
			merged[id] = show
		}
	}
	return merged
}

// history/<host>.json owns playback, so replay and compaction must not persist it.
func ClearPlaybackHistory(state *core.WatchlistState) {
	for id, item := range state.Items {
		state.Items[id] = core.WithoutPlaybackFields(item)
	}
	for id, item := range state.Trash {
		state.Trash[id] = core.WithoutPlaybackFields(item)
	}
}

// historyPathMatchesItem validates heuristic history paths against current item
// data; explicitly reported records bypass this check in applyWatchHistoryToState.
func historyPathMatchesItem(path string, item core.MediaItem) bool {
	path = strings.TrimSpace(path)
	if path == "" {
		return true
	}
	title := strings.TrimSpace(item.Title)
	if title == "" {
		// Nothing to validate against: keep the record rather than erase real
		// playback just because the item has no title.
		return true
	}
	cleanPath := filepath.Clean(path)
	if localPathOwnsPlayedPath(watchShowMatcher{localPath: item.LocalPath}, cleanPath) {
		return true
	}
	return PathMatchesTitle(cleanPath, title)
}

// A stored play sits beside the last-watched path, so it earns the same trust:
// an unreported local path must name this item, or the menu would offer another
// title's file. A torrent entry is the stream's own name, checked when it was
// recorded.
func matchingViewHistory(entries []core.ViewHistoryEntry, item core.MediaItem) []core.ViewHistoryEntry {
	kept := make([]core.ViewHistoryEntry, 0, len(entries))
	for _, entry := range entries {
		if strings.EqualFold(entry.Kind, core.ViewHistoryTorrent) ||
			historyPathMatchesItem(entry.Path, item) {
			kept = append(kept, entry)
		}
	}
	return core.CloneViewHistory(kept)
}

// mergeHostWatchHistory updates only the snapshot named for this host. The API
// still merges every host when it reads the directory; writing that union back
// here would make peer plays look like local playback on the next sync.
func MergeHostWatchHistory(baseDir, hostname string, current []LocalShowWatchHistory) (known, merged []LocalShowWatchHistory, err error) {
	path := GetHistoryFilePath(baseDir, hostname)
	snapshot, err := readWatchHistorySnapshotFile(path)
	if err != nil && !errors.Is(err, os.ErrNotExist) {
		return nil, nil, err
	}
	if err == nil {
		known = assignWatchHistoryHostname(snapshot.Shows, hostname)
	}
	current = assignWatchHistoryHostname(current, hostname)
	merged = MergeLocalWatchHistory(known, current)
	if merged == nil {
		merged = []LocalShowWatchHistory{}
	}
	return known, merged, nil
}

func ApplyWatchHistoryToState(state *core.WatchlistState, history map[string]LocalShowWatchHistory) {
	ClearPlaybackHistory(state)
	apply := func(item core.MediaItem) core.MediaItem {
		show, ok := history[core.CleanID(item.ID)]
		if !ok {
			return item
		}

		if !show.LastWatchedAt.IsZero() &&
			(show.Reported || historyPathMatchesItem(show.LastWatchedPath, item)) {
			at := show.LastWatchedAt.UTC()
			item.LastWatchedAt = &at
			if show.LastWatchedPath != "" {
				path := show.LastWatchedPath
				item.LastWatchedPath = &path
			}
			item.LastWatchedPosition = core.ClonePointer(show.LastWatchedPosition)
		}

		if !show.TorrentLastWatchedAt.IsZero() {
			at := show.TorrentLastWatchedAt.UTC()
			item.TorrentLastWatchedAt = &at
			if show.TorrentLastWatchedPath != "" {
				path := show.TorrentLastWatchedPath
				item.TorrentLastWatchedPath = &path
			}
			item.TorrentLastWatchedPosition = core.ClonePointer(show.TorrentLastWatchedPosition)
			item.TorrentLastWatchedSource = core.ClonePointer(show.TorrentLastWatchedSource)
			item.TorrentLastWatchedHash = core.ClonePointer(show.TorrentLastWatchedHash)
			item.TorrentLastWatchedFileID = core.ClonePointer(show.TorrentLastWatchedFileID)
		}
		if show.Reported {
			item.ViewHistory = core.CloneViewHistory(show.ViewHistory)
		} else {
			item.ViewHistory = matchingViewHistory(show.ViewHistory, item)
		}
		return item
	}

	for id, item := range state.Items {
		state.Items[id] = apply(item)
	}
	for id, item := range state.Trash {
		state.Trash[id] = apply(item)
	}
}

// A record preserved across a trimmed log must not keep a match the matcher
// rejected. An episode file name is enough: it names the played unit even when
// the title heuristics miss it.
var episodeCodeRegex = mediamatch.EpisodeCodeRegex

func PathMatchesTitle(path, title string) bool {
	if path == "" || title == "" {
		return false
	}
	pt := core.PrepareTitle(title)
	for _, candidate := range candidatesFromHistoryPath(path) {
		if episodeCodeRegex.MatchString(candidate) || core.PrepareName(candidate).Matches(pt) {
			return true
		}
	}
	return false
}

type playbackSide struct {
	at       time.Time
	path     string
	position *float64
	reported bool
	torrent  bool
	source   *string
	hash     *string
	fileID   *int64
}

func (record LocalShowWatchHistory) localSide() playbackSide {
	return playbackSide{
		at: record.LastWatchedAt, path: record.LastWatchedPath,
		position: record.LastWatchedPosition, reported: record.Reported,
	}
}

func (record LocalShowWatchHistory) torrentSide() playbackSide {
	return playbackSide{
		at: record.TorrentLastWatchedAt, path: record.TorrentLastWatchedPath,
		position: record.TorrentLastWatchedPosition, torrent: true,
		source: record.TorrentLastWatchedSource, hash: record.TorrentLastWatchedHash,
		fileID: record.TorrentLastWatchedFileID,
	}
}

// samePlaybackFile treats a torrent file named with and without its folder as
// the same episode: the stream URL only carries the base name, while the
// launcher reports the torrent-relative path that keeps the season folder.
func samePlaybackFile(left, right string, torrent bool) bool {
	if left == right {
		return true
	}
	if !torrent || left == "" || right == "" {
		return false
	}
	left = pathpkg.Clean(strings.ReplaceAll(left, `\`, "/"))
	right = pathpkg.Clean(strings.ReplaceAll(right, `\`, "/"))
	if !strings.EqualFold(pathpkg.Base(left), pathpkg.Base(right)) {
		return false
	}
	leftDir, rightDir := pathpkg.Dir(left), pathpkg.Dir(right)
	if leftDir != "." && rightDir != "." {
		// Both paths name a folder, so they are the same file only inside the
		// same one: "Season 1/01.mkv" is not "Season 2/01.mkv".
		return leftDir == rightDir
	}
	return true
}

func samePlaybackSideFile(left, right playbackSide) bool {
	if left.torrent {
		// A path basename can collide across different torrent swarms. Known
		// identity fields are vetoes; paths remain the fallback when either side
		// lacks enough identity to compare.
		if left.hash != nil && right.hash != nil {
			leftHash := strings.ToLower(strings.TrimSpace(*left.hash))
			rightHash := strings.ToLower(strings.TrimSpace(*right.hash))
			if leftHash != "" && rightHash != "" && leftHash != rightHash {
				return false
			}
		}
		if left.fileID != nil && right.fileID != nil && *left.fileID != *right.fileID {
			return false
		}
	}
	return samePlaybackFile(left.path, right.path, left.torrent)
}

func mergePlaybackSide(previous, current playbackSide) playbackSide {
	winner, loser := current, previous
	if previous.at.After(current.at) {
		winner, loser = previous, current
	}
	if winner.torrent && !samePlaybackSideFile(winner, loser) {
		return winner
	}
	if winner.path == "" {
		winner.path = loser.path
		winner.position = core.ClonePointer(loser.position)
		winner.reported = loser.reported
		winner.source = core.ClonePointer(loser.source)
		winner.hash = core.ClonePointer(loser.hash)
		winner.fileID = core.ClonePointer(loser.fileID)
		return winner
	}
	if samePlaybackSideFile(winner, loser) {
		// A stale player may report last; never move the resume point backwards.
		winner.position = core.FurthestPosition(winner.position, loser.position)
		// The same file, so a report that named the item explicitly still proves
		// this path belongs to it. Dropping the flag let the matcher reject a
		// name that does not resemble the title and erase the playback.
		winner.reported = winner.reported || loser.reported
		// A stop report carries no magnet; keep the one the play report stored.
		if winner.source == nil {
			winner.source = core.ClonePointer(loser.source)
		}
		if winner.hash == nil {
			winner.hash = core.ClonePointer(loser.hash)
		}
		if winner.fileID == nil {
			winner.fileID = core.ClonePointer(loser.fileID)
		}
	}
	return winner
}

func MergeWatchHistoryRecord(previous, current LocalShowWatchHistory) LocalShowWatchHistory {
	local := mergePlaybackSide(previous.localSide(), current.localSide())
	torrent := mergePlaybackSide(previous.torrentSide(), current.torrentSide())

	title := current.Title
	if title == "" {
		title = previous.Title
	}
	return LocalShowWatchHistory{
		ID:                         current.ID,
		Title:                      title,
		LastWatchedAt:              local.at,
		LastWatchedPath:            local.path,
		LastWatchedPosition:        local.position,
		TorrentLastWatchedAt:       torrent.at,
		TorrentLastWatchedPath:     torrent.path,
		TorrentLastWatchedPosition: torrent.position,
		TorrentLastWatchedSource:   torrent.source,
		TorrentLastWatchedHash:     torrent.hash,
		TorrentLastWatchedFileID:   torrent.fileID,
		Reported:                   local.reported,
		ViewHistory:                core.MergeViewHistory(previous.ViewHistory, current.ViewHistory),
	}
}

// The log is trimmed over time, so merged history is the durable store: entries
// the log no longer mentions are kept and a recorded path survives file deletion.
// Sorted by id so snapshots stay stable.
func MergeLocalWatchHistory(previous, current []LocalShowWatchHistory) []LocalShowWatchHistory {
	merged := make(map[string]LocalShowWatchHistory, len(previous)+len(current))
	for _, show := range previous {
		// Entries absent from the scan survive a trim, but only while their path
		// still matches the show (no lingering partial-word matches). An
		// explicitly reported item is trusted: the player knew what it played.
		if show.LastWatchedPath != "" && show.Title != "" && !show.Reported &&
			!PathMatchesTitle(show.LastWatchedPath, show.Title) {
			continue
		}
		if existing, exists := merged[show.ID]; exists {
			merged[show.ID] = MergeWatchHistoryRecord(existing, show)
			continue
		}
		merged[show.ID] = show
	}

	for _, show := range current {
		prev, exists := merged[show.ID]
		if !exists {
			merged[show.ID] = show
			continue
		}
		merged[show.ID] = MergeWatchHistoryRecord(prev, show)
	}

	shows := make([]LocalShowWatchHistory, 0, len(merged))
	for _, show := range merged {
		shows = append(shows, show)
	}
	slices.SortFunc(shows, func(a, b LocalShowWatchHistory) int {
		return strings.Compare(a.ID, b.ID)
	})
	return shows
}

func ResolveLocalHostname(hostname string) (string, error) {
	hostname = strings.TrimSpace(hostname)
	if hostname != "" {
		return hostname, nil
	}
	h, err := os.Hostname()
	if err != nil {
		return "", fmt.Errorf("resolve hostname: %w", err)
	}
	if strings.TrimSpace(h) == "" {
		return "", errors.New("resolve hostname: empty hostname")
	}
	return h, nil
}

func watchHistoryEqual(left, right []LocalShowWatchHistory) bool {
	return !WatchHistoryDiffers(left, right, false)
}

// With ignoreTimes only path and position are compared: a mere timestamp refresh
// must not rewrite (and commit) the snapshot.
func WatchHistoryDiffers(left, right []LocalShowWatchHistory, ignoreTimes bool) bool {
	if len(left) != len(right) {
		return true
	}
	for i := range left {
		if !sameWatchHistoryRecord(left[i], right[i], ignoreTimes) {
			return true
		}
	}
	return false
}

func sameWatchHistoryRecord(left, right LocalShowWatchHistory, ignoreTimes bool) bool {
	if left.ID != right.ID || left.Title != right.Title || left.LastWatchedPath != right.LastWatchedPath ||
		left.TorrentLastWatchedPath != right.TorrentLastWatchedPath || left.Reported != right.Reported ||
		!core.SameOptional(left.TorrentLastWatchedSource, right.TorrentLastWatchedSource) ||
		!core.SameOptional(left.TorrentLastWatchedHash, right.TorrentLastWatchedHash) ||
		!core.SameOptional(left.TorrentLastWatchedFileID, right.TorrentLastWatchedFileID) ||
		!core.ViewHistoryEqual(left.ViewHistory, right.ViewHistory, ignoreTimes) {
		return false
	}
	if !ignoreTimes && (!left.LastWatchedAt.Equal(right.LastWatchedAt) ||
		!left.TorrentLastWatchedAt.Equal(right.TorrentLastWatchedAt)) {
		return false
	}
	return core.SameOptional(left.LastWatchedPosition, right.LastWatchedPosition) &&
		core.SameOptional(left.TorrentLastWatchedPosition, right.TorrentLastWatchedPosition)
}

func assignWatchHistoryHostname(shows []LocalShowWatchHistory, hostname string) []LocalShowWatchHistory {
	hostname = strings.TrimSpace(hostname)
	for i := range shows {
		if len(shows[i].ViewHistory) == 0 {
			continue
		}
		shows[i].ViewHistory = core.CloneViewHistory(shows[i].ViewHistory)
		for j := range shows[i].ViewHistory {
			if shows[i].ViewHistory[j].Hostname == "" {
				shows[i].ViewHistory[j].Hostname = hostname
			}
		}
	}
	return shows
}
