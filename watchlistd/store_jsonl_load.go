// Journal scan and load, including the snapshot offset fast path.

package watchlist

import (
	"bufio"
	"bytes"
	"context"
	"encoding/json/v2"
	"errors"
	"fmt"
	"io"
	"log/slog"
	"os"
	"path/filepath"
	"strings"
)

func (store *JSONLStore) Load(ctx context.Context) ([]Event, error) {
	store.mu.Lock()
	defer store.mu.Unlock()
	return store.loadLocked(ctx)
}

func (store *JSONLStore) loadLocked(ctx context.Context) ([]Event, error) {
	return store.loadJournalsLocked(ctx, nil)
}

type journalSource struct {
	path    string
	nodeID  string
	index   journalIndex
	indexed bool
}

// journalSources lists every node journal and archived journal. found is false
// only when the events directory does not exist, which callers report as an
// empty journal rather than an error.
func journalSources(rootDir string, useIndexes bool) (sources []journalSource, found bool, err error) {
	eventDir := filepath.Join(rootDir, eventsDirName)
	entries, err := os.ReadDir(eventDir)
	if errors.Is(err, os.ErrNotExist) {
		return nil, false, nil
	}
	if err != nil {
		return nil, false, fmt.Errorf("read event journal directory: %w", err)
	}
	addSource := func(path, nodeID string) {
		source := journalSource{path: path, nodeID: nodeID}
		if useIndexes {
			if info, err := os.Stat(path); err == nil {
				source.index, source.indexed = matchingJournalIndex(path, info)
			}
		}
		sources = append(sources, source)
	}
	for _, entry := range entries {
		if entry.IsDir() || filepath.Ext(entry.Name()) != journalFileExt {
			continue
		}
		nodeID := strings.TrimSuffix(entry.Name(), journalFileExt)
		if !validNodeID(nodeID) {
			return nil, false, fmt.Errorf("invalid event journal filename %q", entry.Name())
		}
		addSource(filepath.Join(eventDir, entry.Name()), nodeID)
	}
	archiveRoot := filepath.Join(eventDir, journalArchiveDirName)
	nodeDirs, err := os.ReadDir(archiveRoot)
	if errors.Is(err, os.ErrNotExist) {
		nodeDirs = nil
	} else if err != nil {
		return nil, false, fmt.Errorf("read journal archive directory: %w", err)
	}
	for _, nodeDir := range nodeDirs {
		if !nodeDir.IsDir() {
			continue
		}
		nodeID := nodeDir.Name()
		if !validNodeID(nodeID) {
			return nil, false, fmt.Errorf("invalid archived journal node directory %q", nodeID)
		}
		archiveNodeDir := filepath.Join(archiveRoot, nodeID)
		files, err := os.ReadDir(archiveNodeDir)
		if err != nil {
			return nil, false, fmt.Errorf("read journal archive for %s: %w", nodeID, err)
		}
		for _, file := range files {
			if file.IsDir() || filepath.Ext(file.Name()) != journalFileExt {
				continue
			}
			addSource(filepath.Join(archiveNodeDir, file.Name()), nodeID)
		}
	}
	return sources, true, nil
}

// nodesNeedingFullScan returns the nodes whose indexed journals might overlap.
// Duplicated sequences make a snapshot offset insufficient proof that every
// earlier event is covered, so those nodes are replayed in full.
func nodesNeedingFullScan(sources []journalSource, useIndexes bool) map[string]bool {
	if !useIndexes {
		return nil
	}
	filesByNode := make(map[string][]journalSource)
	for _, source := range sources {
		filesByNode[source.nodeID] = append(filesByNode[source.nodeID], source)
	}
	forceFullScan := make(map[string]bool)
	for nodeID, files := range filesByNode {
		if len(files) < 2 {
			continue
		}
		if !indexedJournalsAreDisjoint(files) {
			forceFullScan[nodeID] = true
		}
	}
	return forceFullScan
}

func indexedJournalsAreDisjoint(files []journalSource) bool {
	for _, file := range files {
		if !file.indexed || file.index.CorruptLines != 0 ||
			file.index.MinSequence == 0 || file.index.MaxSequence == 0 {
			return false
		}
	}
	for i := range files {
		for j := i + 1; j < len(files); j++ {
			left, right := files[i].index, files[j].index
			if left.MinSequence <= right.MaxSequence && right.MinSequence <= left.MaxSequence {
				return false
			}
		}
	}
	return true
}

func (store *JSONLStore) loadJournalsLocked(ctx context.Context, offsets map[string]uint64) ([]Event, error) {
	store.journalCorruptLines = 0
	useIndexes := offsets != nil
	sources, found, err := journalSources(store.rootDir, useIndexes)
	if err != nil {
		return nil, err
	}
	if !found {
		return []Event{}, nil
	}
	forceFullScan := nodesNeedingFullScan(sources, useIndexes)

	var events []Event
	for _, source := range sources {
		if err := ctx.Err(); err != nil {
			return nil, err
		}
		useSnapshot := useIndexes && !forceFullScan[source.nodeID]
		if err := store.loadJournalFile(ctx, source.path, source.nodeID, offsets[source.nodeID], useSnapshot, &events, &store.journalCorruptLines); err != nil {
			return nil, err
		}
	}
	return events, nil
}

func (store *JSONLStore) loadJournalFile(ctx context.Context, path, nodeID string, offset uint64,
	useSnapshot bool, events *[]Event, corruptLines *uint64,
) error {
	if err := ctx.Err(); err != nil {
		return err
	}
	var start int64
	if useSnapshot {
		if info, err := os.Stat(path); err == nil {
			if index, ok := matchingJournalIndex(path, info); ok && index.CorruptLines == 0 {
				// Duplicated sequences mean an offset alone cannot prove coverage.
				if index.Monotonic && index.MaxSequence <= offset {
					return nil
				}
				if index.Monotonic && info.Size() > journalTailWindow {
					if boundary, ok := journalTailStart(path, info.Size(), offset); ok {
						if boundary >= info.Size() {
							return nil
						}
						if sequence, ok := firstJournalSequence(path, boundary); ok && sequence > offset {
							start = boundary
						}
					}
				}
			}
		}
	}
	before, _ := os.Stat(path)
	result, err := scanJournal(ctx, path, nodeID, start, func(event Event) { *events = append(*events, event) })
	if err != nil {
		return err
	}
	*corruptLines += result.CorruptLines
	if start == 0 {
		cacheJournalScan(path, before, result)
	}
	return nil
}

type journalScan struct {
	MinSequence  uint64
	MaxSequence  uint64
	CorruptLines uint64
	Monotonic    bool
}

const maxEventLineBytes = 16 * 1024 * 1024

func journalScanner(file *os.File) *bufio.Scanner {
	limit := maxEventLineBytes
	// Older writers could commit larger lines. Give a preexisting file enough
	// room to replay those events without weakening the append limit.
	if info, err := file.Stat(); err == nil && info.Size() >= int64(limit) {
		limit = int(min(info.Size(), int64(int(^uint(0)>>1)-1))) + 1
	}
	scanner := bufio.NewScanner(file)
	scanner.Buffer(make([]byte, 64*1024), limit)
	return scanner
}

func scanJournal(ctx context.Context, path, nodeID string, start int64, onEvent func(Event)) (journalScan, error) {
	file, err := os.Open(path)
	if err != nil {
		return journalScan{}, fmt.Errorf("open event journal %q: %w", path, err)
	}
	if start > 0 {
		if _, err := file.Seek(start, io.SeekStart); err != nil {
			_ = file.Close()
			return journalScan{}, fmt.Errorf("seek event journal %q: %w", path, err)
		}
	}
	scanner := journalScanner(file)
	line := 0
	result := journalScan{Monotonic: true}
	var previousSequence uint64
	havePrevious := false
	for scanner.Scan() {
		line++
		if err := ctx.Err(); err != nil {
			_ = file.Close()
			return journalScan{}, err
		}
		// Bytes, not Text: Text copies the line, and replay reads every line.
		if len(bytes.TrimSpace(scanner.Bytes())) == 0 {
			continue
		}
		event, err := decodeEvent(scanner.Bytes())
		if err != nil {
			result.CorruptLines++
			slog.Warn("Skipping malformed watchlist journal line", "path", path, "line", line, "error", err)
			continue
		}
		if event.NodeID != nodeID {
			result.CorruptLines++
			slog.Warn("Skipping watchlist journal event with mismatched node id", "path", path, "line", line, "node_id", event.NodeID)
			continue
		}
		if err := validateEvent(event); err != nil {
			result.CorruptLines++
			slog.Warn("Skipping invalid watchlist journal event", "path", path, "line", line, "event_id", event.ID, "error", err)
			continue
		}
		if result.Monotonic {
			if havePrevious && event.Sequence <= previousSequence {
				result.Monotonic = false
			}
			previousSequence = event.Sequence
			havePrevious = true
		}
		if result.MinSequence == 0 || event.Sequence < result.MinSequence {
			result.MinSequence = event.Sequence
		}
		if event.Sequence > result.MaxSequence {
			result.MaxSequence = event.Sequence
		}
		if onEvent != nil {
			onEvent(event)
		}
	}
	scanErr := scanner.Err()
	closeErr := file.Close()
	if scanErr != nil {
		return journalScan{}, fmt.Errorf("scan event journal %q: %w", path, scanErr)
	}
	if closeErr != nil {
		return journalScan{}, fmt.Errorf("close event journal %q: %w", path, closeErr)
	}
	return result, nil
}

func firstJournalSequence(path string, start int64) (uint64, bool) {
	file, err := os.Open(path)
	if err != nil {
		return 0, false
	}
	defer func() { _ = file.Close() }()
	if _, err := file.Seek(start, io.SeekStart); err != nil {
		return 0, false
	}
	scanner := journalScanner(file)
	for scanner.Scan() {
		trimmed := bytes.TrimSpace(scanner.Bytes())
		if len(trimmed) == 0 {
			continue
		}
		var event Event
		if err := json.Unmarshal(trimmed, &event); err != nil {
			return 0, false
		}
		return event.Sequence, true
	}
	return 0, false
}
