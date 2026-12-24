// Writes this host's watch-history snapshot without copying peer records into it.

package history

import (
	"bytes"
	"context"
	"encoding/json/jsontext"
	"encoding/json/v2"
	"errors"
	"fmt"
	"io"
	"io/fs"
	"log/slog"
	"os"
	"strings"
	"time"

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
)

func EncodeWatchHistorySnapshot(snapshot LocalWatchHistorySnapshot) ([]byte, error) {
	encoded, err := core.MarshalIndent(snapshot, json.Deterministic(true))
	if err != nil {
		return nil, err
	}
	return append(encoded, '\n'), nil
}

func WriteWatchHistorySnapshot(baseDir, hostname string, shows []LocalShowWatchHistory, now time.Time) error {
	targetPath := GetHistoryFilePath(baseDir, hostname)
	data, err := encodeWatchHistorySnapshotPreserving(targetPath, hostname, shows, now)
	if err != nil {
		return fmt.Errorf("encode local watch history snapshot: %w", err)
	}

	if err := core.WriteFileAtomicInDir(targetPath, data, 0o755, 0o644); err != nil {
		return fmt.Errorf("write local watch history snapshot: %w", err)
	}
	invalidateWatchHistoryCache()

	slog.Debug("Exported local watch history snapshot", "hostname", hostname, "count", len(shows))
	return nil
}

// encodeWatchHistorySnapshotPreserving merges the typed shows over the snapshot
// already at path: members this build does not know (a newer build's record or
// root fields) survive the rewrite, while every known field comes from `shows`.
// An unreadable destination is an error, not permission to replace it with the
// typed subset this build can reconstruct.
func encodeWatchHistorySnapshotPreserving(path, hostname string, shows []LocalShowWatchHistory, now time.Time) ([]byte, error) {
	root := map[string]jsontext.Value{}
	previous := map[string]map[string]jsontext.Value{}
	data, err := os.ReadFile(path)
	switch {
	case errors.Is(err, fs.ErrNotExist):
		// First export: nothing to preserve.
	case err != nil:
		return nil, fmt.Errorf("read existing watch history snapshot %s: %w", path, err)
	default:
		if err := json.Unmarshal(data, &root); err != nil {
			return nil, fmt.Errorf("decode existing watch history snapshot %s: %w", path, err)
		}
		if rawShows, ok := root[localWatchHistoryShowsFieldName]; ok {
			var records []map[string]jsontext.Value
			if err := json.Unmarshal(rawShows, &records); err != nil {
				return nil, fmt.Errorf("decode existing watch history shows in %s: %w", path, err)
			}
			for _, record := range records {
				id := ""
				if rawID, ok := record[localShowWatchHistoryIDFieldName]; ok {
					_ = json.Unmarshal(rawID, &id)
				}
				if id = core.CleanID(id); id != "" && previous[id] == nil {
					previous[id] = record
				}
			}
		}
	}

	hostJSON, err := json.Marshal(hostname)
	if err != nil {
		return nil, err
	}
	exportedAtJSON, err := json.Marshal(now)
	if err != nil {
		return nil, err
	}
	records := make([]jsontext.Value, 0, len(shows))
	for _, show := range shows {
		record, err := encodeWatchHistoryRecord(show, previous[core.CleanID(show.ID)])
		if err != nil {
			return nil, fmt.Errorf("encode watch history record %q: %w", show.ID, err)
		}
		records = append(records, record)
	}
	showsJSON, err := json.Marshal(records)
	if err != nil {
		return nil, err
	}
	root[localWatchHistoryHostnameFieldName] = hostJSON
	root[localWatchHistoryExportedAtFieldName] = exportedAtJSON
	root[localWatchHistoryShowsFieldName] = showsJSON

	encoded, err := core.MarshalIndent(root, json.Deterministic(true))
	if err != nil {
		return nil, err
	}
	return append(encoded, '\n'), nil
}

func encodeWatchHistoryRecord(show LocalShowWatchHistory, previous map[string]jsontext.Value) (jsontext.Value, error) {
	return core.OverlayTypedRecord(show, previous, localShowWatchHistoryJSONFields)
}

func ExportLocalWatchHistory(ctx context.Context, baseDir, hostname string, force bool) (bool, error) {
	LocalWatchHistoryMu.Lock()
	defer LocalWatchHistoryMu.Unlock()

	if strings.TrimSpace(baseDir) == "" {
		baseDir = core.GetBaseDir()
	}
	hostname, err := ResolveLocalHostname(hostname)
	if err != nil {
		return false, err
	}
	now := time.Now().UTC()
	mpvPath := GetMpvHistoryPath()

	if !force && !ShouldExportLocalWatchHistory(baseDir, hostname, mpvPath, now) {
		return false, nil
	}

	current, err := CollectLocalWatchHistory(ctx, mpvPath)
	if err != nil {
		return false, err
	}
	releaseRootLock, err := core.AcquireWatchlistLock(baseDir)
	if err != nil {
		return false, fmt.Errorf("lock watchlist storage for history export: %w", err)
	}
	_, shows, err := MergeHostWatchHistory(baseDir, hostname, current)
	if err != nil {
		releaseRootLock()
		return false, fmt.Errorf("read local watch history snapshot: %w", err)
	}
	// A snapshot whose shows are unchanged would only move exported_at, which
	// turns every periodic export into a useless commit in the dotfiles repo.
	// The attempt itself is still stamped in the cache so the throttle holds.
	targetPath := GetHistoryFilePath(baseDir, hostname)
	if !watchHistorySnapshotMatches(targetPath, shows) {
		if err := WriteWatchHistorySnapshot(baseDir, hostname, shows, now); err != nil {
			releaseRootLock()
			return false, err
		}
	}
	releaseRootLock()
	core.RecordWatchHistoryExported(hostname, now)
	return true, nil
}

// watchHistorySnapshotMatches reports whether the file already holds exactly
// these shows. A missing or unreadable file never matches, so it is repaired.
func watchHistorySnapshotMatches(path string, shows []LocalShowWatchHistory) bool {
	data, err := os.ReadFile(path)
	if err != nil {
		return false
	}
	var snapshot LocalWatchHistorySnapshot
	if err := json.Unmarshal(data, &snapshot); err != nil {
		return false
	}
	return watchHistoryEqual(snapshot.Shows, shows)
}

// Tracks ingested log bytes so a playback reads only appended lines.
type mpvLogTail struct {
	path      string
	offset    int64
	lineIndex int64
	file      os.FileInfo
}

var MpvLogTailState mpvLogTail

// rescan reports a truncated or replaced log; SimpleHistory rewrites the file
// when trimming or replacing an entry, so the caller must parse it whole.
func (tail *mpvLogTail) readAppended(path string, info os.FileInfo) (lines []string, firstLine int64, rescan bool, err error) {
	if tail.path != path || tail.offset > info.Size() ||
		(tail.file != nil && (!os.SameFile(tail.file, info) ||
			(info.Size() == tail.offset && !tail.file.ModTime().Equal(info.ModTime())))) {
		return nil, 0, true, nil
	}
	if info.Size() == tail.offset {
		tail.file = info
		return nil, 0, false, nil
	}

	file, err := os.Open(path)
	if err != nil {
		return nil, 0, false, fmt.Errorf("open mpv history: %w", err)
	}
	defer func() { _ = file.Close() }()
	if _, err := file.Seek(tail.offset, io.SeekStart); err != nil {
		return nil, 0, false, fmt.Errorf("seek mpv history: %w", err)
	}
	buffer := make([]byte, info.Size()-tail.offset)
	read, readErr := io.ReadFull(file, buffer)
	if readErr != nil && !errors.Is(readErr, io.ErrUnexpectedEOF) {
		return nil, 0, false, fmt.Errorf("read mpv history: %w", readErr)
	}
	buffer = buffer[:read]
	// A fragment without its newline is still being written; wait for the next event.
	end := bytes.LastIndexByte(buffer, '\n')
	if end < 0 {
		return nil, 0, false, nil
	}
	complete := buffer[:end+1]
	tail.offset += int64(len(complete))
	tail.file = info
	firstLine = tail.lineIndex
	tail.lineIndex += int64(bytes.Count(complete, []byte{'\n'}))
	return strings.Split(strings.TrimSuffix(string(complete), "\n"), "\n"), firstLine, false, nil
}

func (tail *mpvLogTail) reset(path string, info os.FileInfo, lineIndex int64) {
	tail.path = path
	tail.offset = info.Size()
	tail.file = info
	tail.lineIndex = lineIndex
}

func (tail *mpvLogTail) Invalidate() {
	*tail = mpvLogTail{}
}

// Publishes plays appended since the last call, including those logged while no
// GUI was open. Appends matching no item, and no-op merges, publish nothing.
func ExportAppendedWatchHistory(ctx context.Context, baseDir, hostname string) (bool, error) {
	LocalWatchHistoryMu.Lock()
	defer LocalWatchHistoryMu.Unlock()

	if strings.TrimSpace(baseDir) == "" {
		baseDir = core.GetBaseDir()
	}
	hostname, err := ResolveLocalHostname(hostname)
	if err != nil {
		return false, err
	}
	mpvPath := GetMpvHistoryPath()
	if mpvPath == "" {
		return false, nil
	}
	info, statErr := os.Stat(mpvPath)
	if errors.Is(statErr, os.ErrNotExist) {
		MpvLogTailState.Invalidate()
		return false, nil
	}
	if statErr != nil {
		return false, fmt.Errorf("stat mpv history: %w", statErr)
	}

	candidateTail := MpvLogTailState
	lines, firstLine, rescan, err := candidateTail.readAppended(mpvPath, info)
	if err != nil {
		return false, err
	}

	var current []LocalShowWatchHistory
	if rescan {
		shows, lineIndex, scanErr := scanMpvHistoryLog(ctx, mpvPath, historyItemsLoader())
		if scanErr != nil {
			return false, scanErr
		}
		// Continue from the pre-scan size; anything appended meanwhile is next time's.
		candidateTail.reset(mpvPath, info, lineIndex)
		current = shows
		if len(current) == 0 {
			MpvLogTailState = candidateTail
			return false, nil
		}
	} else {
		if len(lines) == 0 {
			MpvLogTailState = candidateTail
			return false, nil
		}
		current, _, err = collectWatchHistoryLines(ctx, historyItemsLoader(), strings.NewReader(strings.Join(lines, "\n")), firstLine)
		if err != nil {
			return false, err
		}
		if len(current) == 0 {
			MpvLogTailState = candidateTail
			return false, nil
		}
	}

	releaseRootLock, err := core.AcquireWatchlistLock(baseDir)
	if err != nil {
		return false, fmt.Errorf("lock watchlist storage for appended history export: %w", err)
	}
	defer releaseRootLock()
	known, shows, err := MergeHostWatchHistory(baseDir, hostname, current)
	if err != nil {
		return false, fmt.Errorf("read local watch history snapshot: %w", err)
	}
	if watchHistoryEqual(known, shows) {
		MpvLogTailState = candidateTail
		return false, nil
	}
	if err := WriteWatchHistorySnapshot(baseDir, hostname, shows, time.Now().UTC()); err != nil {
		return false, err
	}
	MpvLogTailState = candidateTail
	return true, nil
}

func invalidateWatchHistoryCache() {
	watchHistoryCacheInvalidator()
}
