// Playback reports: watch history, resume position and watched state.

package playback

import (
	"context"
	"errors"
	"fmt"
	"log/slog"

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	history "github.com/actions-bot-builder/dotfiles/watchlistd/media/history"
	lan "github.com/actions-bot-builder/dotfiles/watchlistd/media/lan"
	storage "github.com/actions-bot-builder/dotfiles/watchlistd/storage"

	pathpkg "path"
	"strings"
	"time"
)

type PlaybackEvent string

const (
	PlaybackEventPlay     PlaybackEvent = "play"
	PlaybackEventPause    PlaybackEvent = "pause"
	PlaybackEventStop     PlaybackEvent = "stop"
	PlaybackEventShutdown PlaybackEvent = "shutdown"
)

type PlaybackReport struct {
	Path     string
	Position float64
	Duration float64
	// Event is what the player was doing: play, pause, stop or shutdown. A
	// play carries no stop, so it only marks when the file was last played.
	Event         PlaybackEvent
	ItemID        string
	PlayedAt      time.Time
	TorrentSource string
	// Torrent-relative path of the played file, when the launcher knows it. The
	// stream URL carries only the base name, which loses the season folder.
	TorrentFile string
}

func RecordPlaybackReport(ctx context.Context, baseDir string, report PlaybackReport) ([]string, error) {
	history.LocalWatchHistoryMu.Lock()
	defer history.LocalWatchHistoryMu.Unlock()

	if strings.TrimSpace(baseDir) == "" {
		baseDir = core.GetBaseDir()
	}
	target, ignored, err := resolvePlaybackTarget(report)
	if err != nil || ignored {
		return nil, err
	}
	hostname, err := history.ResolveLocalHostname("")
	if err != nil {
		return nil, err
	}
	playedAt := report.PlayedAt.UTC()
	if playedAt.IsZero() {
		playedAt = time.Now().UTC()
	}

	items, err := storage.LoadItemsWithError()
	if err != nil {
		return nil, fmt.Errorf("load watchlist items for playback report: %w", err)
	}
	matched := matchPlaybackItems(items, report.ItemID, target.path)
	if len(matched) == 0 {
		return nil, nil
	}

	position := stoppedPosition(report)
	current := make([]history.LocalShowWatchHistory, 0, len(matched))
	for _, item := range matched {
		current = append(current, playbackHistoryRecord(item, report, target, playedAt, position))
	}
	saved, err := persistPlaybackHistory(baseDir, hostname, current)
	if err != nil {
		return nil, err
	}
	if !saved {
		return nil, nil
	}
	ids := make([]string, 0, len(matched))
	for _, item := range matched {
		ids = append(ids, item.ID)
	}
	slog.Debug("Watchlist: recorded playback report", "items", ids, "path", target.path, "position", report.Position,
		"event", report.Event, "duration", report.Duration)
	return ids, nil
}

// playbackTarget is the media file a report names, with a torrent stream URL
// reduced to the file behind it.
type playbackTarget struct {
	path      string
	stream    bool
	streamRef history.TorrentStreamRef
}

// resolvePlaybackTarget reports `ignored` for a stream URL the daemon cannot
// parse: it names no local file, so the report is dropped rather than failing.
func resolvePlaybackTarget(report PlaybackReport) (target playbackTarget, ignored bool, err error) {
	path := strings.TrimSpace(report.Path)
	if path == "" {
		return playbackTarget{}, false, errors.New("playback report path is required")
	}
	if !history.IsStreamURL(path) {
		return playbackTarget{path: path}, false, nil
	}
	ref, ok := history.ParseTorrentStreamURL(path)
	if !ok {
		// Not a torrent stream: a peer's served copy or a web URL. Neither names
		// a file on this host, so the report has nothing to record.
		return playbackTarget{}, true, nil
	}
	target = playbackTarget{path: ref.FileName, stream: true, streamRef: ref}
	if file := cleanTorrentFilePath(report.TorrentFile); file != "" &&
		pathpkg.Base(file) == pathpkg.Base(ref.FileName) {
		target.path = file
	}
	return target, false, nil
}

// viewHistoryEntry is this play as a row the UI can reopen: a torrent keeps the
// identity needed to resume it, a local file keeps the path its host owns.
func viewHistoryEntry(report PlaybackReport, target playbackTarget, at time.Time,
	position *float64) core.ViewHistoryEntry {
	entry := core.ViewHistoryEntry{Path: target.path, At: at, Position: position, Kind: core.ViewHistoryLocal}
	if !target.stream {
		return entry
	}
	entry.Kind = core.ViewHistoryTorrent
	source := strings.TrimSpace(report.TorrentSource)
	hash := history.InfoHashFromSource(source)
	if hash == "" {
		hash = target.streamRef.Hash
	}
	if source == "" && hash != "" {
		source = hash
	}
	if source != "" {
		entry.Source = &source
	}
	if hash != "" {
		entry.Hash = &hash
	}
	if target.streamRef.HasFileID {
		fileID := target.streamRef.FileID
		entry.FileID = &fileID
	}
	return entry
}

// stoppedPosition is where a session left off. A play event only says playback
// started, and zero carries no resume information.
func stoppedPosition(report PlaybackReport) *float64 {
	if report.Event == PlaybackEventPlay || report.Position <= 0 {
		return nil
	}
	stopped := report.Position
	return &stopped
}

func playbackHistoryRecord(item core.MediaItem, report PlaybackReport, target playbackTarget,
	playedAt time.Time, position *float64) history.LocalShowWatchHistory {
	record := history.LocalShowWatchHistory{
		ID:          item.ID,
		Title:       item.Title,
		ViewHistory: []core.ViewHistoryEntry{viewHistoryEntry(report, target, playedAt, position)},
	}
	if target.stream {
		fillTorrentPlayback(&record, report, target, playedAt, position)
		return record
	}
	record.LastWatchedAt = playedAt
	record.LastWatchedPath = target.path
	record.LastWatchedPosition = position
	// The player named this item; a file name that does not resemble the title
	// must not erase the playback later.
	reportedID := core.CleanID(report.ItemID)
	record.Reported = reportedID != "" && core.CleanID(item.ID) == reportedID
	return record
}

// A stream report names its torrent only partly: the player may send the magnet,
// only the info hash, or neither while the URL still carries it.
func fillTorrentPlayback(record *history.LocalShowWatchHistory, report PlaybackReport, target playbackTarget,
	playedAt time.Time, position *float64) {
	record.TorrentLastWatchedAt = playedAt
	record.TorrentLastWatchedPath = target.path
	record.TorrentLastWatchedPosition = position

	source := strings.TrimSpace(report.TorrentSource)
	hash := history.InfoHashFromSource(source)
	if hash == "" {
		hash = target.streamRef.Hash
	}
	if source == "" && hash == "" {
		source = target.streamRef.Hash
	}
	if source != "" {
		record.TorrentLastWatchedSource = &source
	}
	if hash != "" {
		record.TorrentLastWatchedHash = &hash
	}
	if target.streamRef.HasFileID {
		fileID := target.streamRef.FileID
		record.TorrentLastWatchedFileID = &fileID
	}
}

// persistPlaybackHistory merges the report into the local snapshot and writes it
// only when it says something new, so a repeated report costs nothing.
func persistPlaybackHistory(baseDir, hostname string, records []history.LocalShowWatchHistory) (bool, error) {
	releaseRootLock, err := core.AcquireWatchlistLock(baseDir)
	if err != nil {
		return false, fmt.Errorf("lock watchlist storage for playback snapshot: %w", err)
	}
	defer releaseRootLock()
	known, merged, err := history.MergeHostWatchHistory(baseDir, hostname, records)
	if err != nil {
		return false, fmt.Errorf("read local watch history snapshot: %w", err)
	}
	if !history.WatchHistoryDiffers(known, merged, true) {
		return false, nil
	}
	if err := history.WriteWatchHistorySnapshot(baseDir, hostname, merged, time.Now().UTC()); err != nil {
		return false, err
	}
	return true, nil
}

// cleanTorrentFilePath keeps a torrent-relative path only when it cannot escape
// its root; the report comes from a local player, but the daemon must never
// store a traversal or an absolute path as a release name.
func cleanTorrentFilePath(value string) string {
	value = strings.TrimSpace(strings.ReplaceAll(value, `\`, "/"))
	if value == "" || strings.HasPrefix(value, "/") || strings.Contains(value, "://") {
		return ""
	}
	cleaned := pathpkg.Clean(value)
	if cleaned == "." || cleaned == ".." || strings.HasPrefix(cleaned, "../") {
		return ""
	}
	return cleaned
}

func matchPlaybackItems(items []core.MediaItem, itemID, playedPath string) []core.MediaItem {
	if id := core.CleanID(itemID); id != "" {
		for _, item := range items {
			if core.CleanID(item.ID) == id {
				return []core.MediaItem{item}
			}
		}
	}

	lan.EnrichLocalPaths(items)
	ids := history.MatchWatchItemIDs(history.WatchShowMatchers(items), playedPath)
	if len(ids) == 0 {
		return nil
	}
	matched := make([]core.MediaItem, 0, len(ids))
	for _, id := range ids {
		for _, item := range items {
			if core.CleanID(item.ID) == core.CleanID(id) {
				matched = append(matched, item)
				break
			}
		}
	}
	return matched
}
