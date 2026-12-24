// Scans the mpv log into this host's watch-history snapshot.

package history

import (
	"bufio"
	"context"
	"encoding/json/v2"
	"fmt"
	"io"
	"log/slog"
	"os"
	"path/filepath"
	"slices"
	"strings"
	"time"

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
)

var historyItemsLoader = func() []core.MediaItem { return nil }

func SetHistoryItemsLoader(fn func() []core.MediaItem) { historyItemsLoader = fn }

var watchHistoryCacheInvalidator = func() {}

func SetWatchHistoryCacheInvalidator(fn func()) { watchHistoryCacheInvalidator = fn }

type watchShowMatcher struct {
	id        string
	title     string
	localPath string
	// Prepared once per scan, not per (log line x candidate x item) comparison.
	prepared core.PreparedTitle
}

// watchRecord is an item's newest playback within one scan of the mpv log.
type watchRecord struct {
	at   time.Time
	path string
	// Set only when the line logged a stop; a newer entry without one keeps it.
	position *float64
}

func CollectLocalWatchHistory(ctx context.Context, mpvPath string) ([]LocalShowWatchHistory, error) {
	shows, _, err := scanMpvHistoryLog(ctx, mpvPath, historyItemsLoader())
	return shows, err
}

// Returns the records plus the line count so callers can continue from the end.
func scanMpvHistoryLog(ctx context.Context, mpvPath string, items []core.MediaItem) ([]LocalShowWatchHistory, int64, error) {
	if mpvPath == "" {
		return nil, 0, nil
	}

	file, err := os.Open(mpvPath)
	if err != nil {
		if os.IsNotExist(err) {
			return nil, 0, nil
		}
		return nil, 0, fmt.Errorf("open mpv history: %w", err)
	}
	defer func() { _ = file.Close() }()

	return collectWatchHistoryLines(ctx, items, file, 0)
}

// firstLineIndex lets reading only appended lines assign the same synthetic
// timestamps as a full scan; the returned index follows the last line read.
func collectWatchHistoryLines(ctx context.Context, items []core.MediaItem, reader io.Reader, firstLineIndex int64) ([]LocalShowWatchHistory, int64, error) {
	if len(items) == 0 {
		return nil, firstLineIndex, nil
	}

	ledger := newMPVHistoryLedger(items)

	scanner := bufio.NewScanner(reader)
	scanner.Buffer(make([]byte, 64*1024), 1024*1024)

	lineIndex := firstLineIndex
	for scanner.Scan() {
		if err := ctx.Err(); err != nil {
			return nil, lineIndex, err
		}
		lineIndex++
		ledger.record(scanner.Text(), lineIndex)
	}

	if err := scanner.Err(); err != nil {
		slog.Warn("Watchlist: error scanning mpv history log", "error", err)
	}

	return ledger.shows(items), lineIndex, nil
}

// mpvHistoryLedger is what a scan keeps: the newest local and torrent watch per
// tracked item, plus the newest known position per file.
type mpvHistoryLedger struct {
	matchers []watchShowMatcher
	local    map[string]watchRecord
	torrent  map[string]watchRecord
	// Keyed by path so a newer entry without a stop cannot erase the last known one.
	byPath map[string]watchRecord
	view   map[string][]core.ViewHistoryEntry
}

func newMPVHistoryLedger(items []core.MediaItem) *mpvHistoryLedger {
	return &mpvHistoryLedger{
		matchers: WatchShowMatchers(items),
		local:    make(map[string]watchRecord),
		torrent:  make(map[string]watchRecord),
		byPath:   make(map[string]watchRecord),
		view:     make(map[string][]core.ViewHistoryEntry),
	}
}

func (ledger *mpvHistoryLedger) record(line string, lineIndex int64) {
	entry, ok := ParseMpvHistoryLine(line)
	if !ok {
		return
	}
	ts := entry.Timestamp
	if ts.IsZero() {
		ts = time.Unix(lineIndex, 0).UTC()
	}
	position, hasPosition := ParseMpvHistoryPosition(line)
	// mpv logs time=0 on open and replaces it with the real stop on close; a
	// start is not a stop (and 0 carries no resume information).
	if hasPosition && position <= 0 {
		hasPosition = false
	}

	records := ledger.local
	kind := core.ViewHistoryLocal
	if entry.Stream {
		records = ledger.torrent
		kind = core.ViewHistoryTorrent
	}
	var stop *float64
	if hasPosition {
		stop = &position
	}
	for _, id := range MatchWatchItemIDs(ledger.matchers, entry.Path) {
		if current, exists := records[id]; !exists || !ts.Before(current.at) {
			records[id] = watchRecord{at: ts, path: entry.Path}
		}
		ledger.view[id] = core.AddViewHistory(ledger.view[id], core.ViewHistoryEntry{
			Path: entry.Path, At: ts, Position: stop, Kind: kind})
		if !hasPosition {
			continue
		}
		if current, exists := ledger.byPath[entry.Path]; !exists || !ts.Before(current.at) {
			ledger.byPath[entry.Path] = watchRecord{at: ts, path: entry.Path, position: &position}
		}
	}
}

// shows is one row per tracked item that the log mentions, in id order.
func (ledger *mpvHistoryLedger) shows(items []core.MediaItem) []LocalShowWatchHistory {
	shows := make([]LocalShowWatchHistory, 0, len(items))
	for _, item := range items {
		local, localOK := ledger.local[item.ID]
		torrent, torrentOK := ledger.torrent[item.ID]
		if (!localOK || local.at.IsZero()) && (!torrentOK || torrent.at.IsZero()) {
			continue
		}

		show := LocalShowWatchHistory{ID: item.ID, Title: item.Title, ViewHistory: ledger.view[item.ID]}
		ledger.applyWatchRecord(local, localOK, playbackFields{
			at: &show.LastWatchedAt, path: &show.LastWatchedPath, position: &show.LastWatchedPosition})
		ledger.applyWatchRecord(torrent, torrentOK, playbackFields{
			at: &show.TorrentLastWatchedAt, path: &show.TorrentLastWatchedPath, position: &show.TorrentLastWatchedPosition})
		shows = append(shows, show)
	}

	slices.SortFunc(shows, func(a, b LocalShowWatchHistory) int {
		return strings.Compare(a.ID, b.ID)
	})
	return shows
}

// playbackFields names one row's playback trio, so both sources copy the same
// three fields and a fourth field cannot be added to only one of them.
type playbackFields struct {
	at       *time.Time
	path     *string
	position **float64
}

// applyWatchRecord copies one source's newest record into the row. The position
// only describes its own file, so only the newest path keeps it.
func (ledger *mpvHistoryLedger) applyWatchRecord(record watchRecord, ok bool, target playbackFields) {
	if !ok || record.at.IsZero() {
		return
	}
	*target.at = record.at
	*target.path = record.path
	*target.position = ledger.knownPosition(record)
}

func (ledger *mpvHistoryLedger) knownPosition(record watchRecord) *float64 {
	if timed, ok := ledger.byPath[record.path]; ok {
		return timed.position
	}
	return record.position
}

func WatchShowMatchers(items []core.MediaItem) []watchShowMatcher {
	matchers := make([]watchShowMatcher, 0, len(items))
	for _, item := range items {
		title := strings.TrimSpace(item.Title)
		matchers = append(matchers, watchShowMatcher{
			id:        item.ID,
			title:     title,
			localPath: item.LocalPath,
			prepared:  core.PrepareTitle(title),
		})
	}
	return matchers
}

// A known local folder owns everything under it; everything else falls back to
// whole-word title matching.
func MatchWatchItemIDs(matchers []watchShowMatcher, playedPath string) []string {
	cleanPath := filepath.Clean(playedPath)
	candidates := candidatesFromHistoryPath(cleanPath)
	prepared := make([]core.PreparedName, len(candidates))
	for i, candidate := range candidates {
		prepared[i] = core.PrepareName(candidate)
	}

	matched := make([]string, 0, 1)
	for _, matcher := range matchers {
		if localPathOwnsPlayedPath(matcher, cleanPath) {
			matched = append(matched, matcher.id)
			continue
		}
		for _, candidate := range prepared {
			// Whole words only: substring matches invent playback ("Q" inside
			// "clipQbittorrent", "Film" inside "Filmstrip").
			if candidate.Matches(matcher.prepared) {
				matched = append(matched, matcher.id)
				break
			}
		}
	}
	return matched
}

func localPathOwnsPlayedPath(matcher watchShowMatcher, playedPath string) bool {
	localPath := strings.TrimSpace(matcher.localPath)
	if localPath == "" {
		return false
	}
	folder := filepath.Clean(core.ExpandHome(localPath))
	return strings.HasPrefix(playedPath, folder+string(filepath.Separator))
}

// readWatchHistorySnapshotFile reports a missing, unreadable, or malformed
// snapshot instead of folding every failure into an empty history.
func readWatchHistorySnapshotFile(path string) (LocalWatchHistorySnapshot, error) {
	data, err := os.ReadFile(path)
	if err != nil {
		return LocalWatchHistorySnapshot{}, err
	}
	var snapshot LocalWatchHistorySnapshot
	if err := json.Unmarshal(data, &snapshot); err != nil {
		return LocalWatchHistorySnapshot{}, fmt.Errorf("decode watch history snapshot %s: %w", path, err)
	}
	return snapshot, nil
}

// Tolerant reader for display and cross-host merges: an unreadable peer must not
// hide the hosts that are readable. Write paths use readWatchHistorySnapshotFile.
func ReadWatchHistorySnapshot(path string) []LocalShowWatchHistory {
	snapshot, err := readWatchHistorySnapshotFile(path)
	if err != nil {
		return nil
	}
	return snapshot.Shows
}
