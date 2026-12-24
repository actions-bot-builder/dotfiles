// Journal append: sequencing, size limits and cache invalidation.

package storage

import (
	"bufio"
	"context"
	"encoding/json/v2"
	"errors"
	"fmt"
	"io"
	"log/slog"
	"os"
	"path/filepath"
	"strings"
	"time"

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
)

func NewJSONLStore(rootDir, nodeID string) (*JSONLStore, error) {
	if strings.TrimSpace(rootDir) == "" {
		return nil, errors.New("watchlist store root directory is required")
	}
	if !core.ValidNodeID(nodeID) {
		return nil, fmt.Errorf("invalid node id %q", nodeID)
	}
	return &JSONLStore{RootDir: rootDir, NodeID: nodeID}, nil
}

func (store *JSONLStore) Append(ctx context.Context, event core.Event) (core.Event, error) {
	store.mu.Lock()
	defer store.mu.Unlock()
	if err := ctx.Err(); err != nil {
		return core.Event{}, err
	}
	if event.NodeID != "" && event.NodeID != store.NodeID {
		return core.Event{}, fmt.Errorf("store for node %q cannot append event for node %q", store.NodeID, event.NodeID)
	}
	event.NodeID = store.NodeID
	if event.ID == "" {
		id, err := core.NewEventID()
		if err != nil {
			return core.Event{}, err
		}
		event.ID = id
	}
	if event.Timestamp.IsZero() {
		event.Timestamp = time.Now().UTC()
	} else {
		event.Timestamp = event.Timestamp.UTC()
	}
	if event.Payload == nil {
		event.Payload = core.EventPayloadData{}
	}
	if err := store.ensureStateLocked(ctx); err != nil {
		return core.Event{}, err
	}
	path := store.journalPath(store.NodeID)
	if err := os.MkdirAll(filepath.Dir(path), 0o750); err != nil {
		return core.Event{}, fmt.Errorf("create event journal directory: %w", err)
	}
	releaseJournalLock, err := core.AcquireWatchlistLock(filepath.Dir(path))
	if err != nil {
		return core.Event{}, fmt.Errorf("lock event journal: %w", err)
	}
	defer releaseJournalLock()
	// Re-read while holding the cross-process journal lock, but only when the
	// files changed: a second store instance may have committed a higher clock
	// or newer state since our cache was populated. The generation check sees
	// that for the cost of a few stats instead of a full journal replay.
	if err := store.refreshStateLocked(ctx); err != nil {
		return core.Event{}, err
	}
	if event.OperationID != "" {
		if prior, found := store.CachedState.OperationReceipts[event.OperationID]; found {
			if prior != event.Fingerprint {
				return core.Event{}, fmt.Errorf("%w: %q", core.ErrOperationIDReused, event.OperationID)
			}
			return event, nil
		}
	}
	if event.Lamport <= store.maxLamport {
		if store.maxLamport == ^uint64(0) {
			return core.Event{}, errors.New("event lamport clock exhausted")
		}
		event.Lamport = store.maxLamport + 1
	}
	if event.Lamport == 0 {
		event.Lamport = 1
	}
	sequence, err := store.nextSequenceLocked(ctx, path)
	if err != nil {
		return core.Event{}, err
	}
	if event.Sequence < sequence {
		event.Sequence = sequence
	}
	if err := core.ValidateEvent(event); err != nil {
		return core.Event{}, err
	}
	encoded, err := EncodeJournalLine(event)
	if err != nil {
		return core.Event{}, err
	}
	// Apply in place: the write lock is held for the whole operation, so no
	// reader observes the mutation, and every failure path below invalidates the
	// cache instead of publishing a half-applied one. Cloning the library here
	// made every append cost grow with the number of items.
	applyErr := core.ApplyEvent(store.CachedState, event)
	if errors.Is(applyErr, core.ErrOperationIDReused) {
		store.invalidateLocked()
		return core.Event{}, applyErr
	}
	if applyErr != nil {
		slog.Warn("Appending watchlist event that cannot apply to cached state", "event_id", event.ID, "error", applyErr)
	}
	preInfo, preInfoErr := os.Stat(path)
	appended, err := appendJournalLine(path, encoded, preInfoErr)
	if err != nil {
		store.invalidateLocked()
		if !appended.wroteBytes {
			return core.Event{}, err
		}
		return event, err
	}
	if appended.newJournal {
		if err := syncJournalDirectory(path); err != nil {
			store.invalidateLocked()
			return event, err
		}
	}
	// Refresh the index so later loads can skip this file; keep scan data only
	// when this append touched the previously scanned tail.
	updateJournalIndexAfterAppend(path, preInfo, event, appended)
	if applyErr != nil {
		store.invalidateLocked()
		store.maxLamport = max(store.maxLamport, event.Lamport)
		store.lastSequence = event.Sequence
		return event, nil
	}
	store.cachedRevision = core.RevisionForState(*store.CachedState)
	// Record the journal stamp this append produced, so the next append reuses
	// this state instead of replaying the event it just wrote.
	if generation, genErr := store.diskGeneration(); genErr == nil {
		store.cachedGeneration = generation
	} else {
		store.cachedGeneration = ""
	}
	store.maxLamport = max(store.maxLamport, event.Lamport)
	store.lastSequence = event.Sequence
	core.GlobalHub.Broadcast()
	return event, nil
}

// journalAppend records how the journal looked before this append, which decides
// whether the cached scan may be trusted afterwards.
type journalAppend struct {
	newJournal        bool
	separatedTornLine bool
	// wroteBytes tells the caller whether a failure may have committed part of
	// the event, which is what the receipt retry policy keys on.
	wroteBytes bool
}

// appendJournalLine writes one encoded event under the journal lock. A torn
// trailing fragment is isolated first so the new event is never glued to it.
func appendJournalLine(path string, encoded []byte, preInfoErr error) (journalAppend, error) {
	appended := journalAppend{newJournal: errors.Is(preInfoErr, os.ErrNotExist)}
	file, err := os.OpenFile(path, os.O_CREATE|os.O_APPEND|os.O_WRONLY, 0o600)
	if err != nil {
		return appended, fmt.Errorf("open event journal: %w", err)
	}
	if info, statErr := file.Stat(); statErr == nil && info.Size() > 0 {
		if lastByte := readLastByte(path, info.Size()); lastByte != '\n' {
			appended.separatedTornLine = true
			if _, err := file.Write([]byte{'\n'}); err != nil {
				// A close failure on a journal file often carries the real I/O error,
				// so keep it in the chain when there is one.
				if closeErr := file.Close(); closeErr != nil {
					return appended, fmt.Errorf("separate torn event journal line: %w (close: %w)", err, closeErr)
				}
				return appended, fmt.Errorf("separate torn event journal line: %w", err)
			}
		}
	} else if statErr != nil {
		// The tail could not be inspected; do not claim a clean index.
		appended.separatedTornLine = true
	}
	appended.wroteBytes = true
	written, err := file.Write(encoded)
	if err == nil && written != len(encoded) {
		err = io.ErrShortWrite
	}
	if err == nil {
		err = file.Sync()
	}
	closeErr := file.Close()
	if err != nil {
		return appended, fmt.Errorf("append event journal: %w", err)
	}
	if closeErr != nil {
		return appended, fmt.Errorf("close event journal: %w", closeErr)
	}
	return appended, nil
}

// The first event of a node's journal also has to make its directory entry
// durable, or a crash can lose the file the event was written to.
func syncJournalDirectory(path string) error {
	directory, openErr := os.Open(filepath.Dir(path))
	if openErr != nil {
		return fmt.Errorf("open event journal directory for sync: %w", openErr)
	}
	syncErr := directory.Sync()
	closeErr := directory.Close()
	if syncErr != nil {
		return fmt.Errorf("sync event journal directory: %w", syncErr)
	}
	if closeErr != nil {
		return fmt.Errorf("close event journal directory: %w", closeErr)
	}
	return nil
}

func updateJournalIndexAfterAppend(path string, preInfo os.FileInfo, event core.Event, appended journalAppend) {
	after, statErr := os.Stat(path)
	if statErr != nil {
		return
	}
	index := JournalIndex{
		Size:        after.Size(),
		ModTimeNano: after.ModTime().UnixNano(),
		MaxSequence: event.Sequence,
	}
	if device, inode, ctimeNano, ok := FileIdentity(after); ok {
		index.Device = device
		index.Inode = inode
		index.CtimeNano = ctimeNano
	}
	switch {
	case appended.newJournal:
		index.MinSequence = event.Sequence
		index.CorruptLines = 0
		index.Monotonic = true
	case !appended.separatedTornLine:
		previous, ok := MatchingJournalIndex(path, preInfo)
		if !ok {
			index.CorruptLines = 1
			break
		}
		index.MinSequence = previous.MinSequence
		index.CorruptLines = previous.CorruptLines
		index.Monotonic = previous.Monotonic && event.Sequence > previous.MaxSequence
	default:
		index.CorruptLines = 1
	}
	WriteJournalIndex(path, index)
}

var ErrEventLineTooLarge = errors.New("event line exceeds journal size limit")

func EncodeJournalLine(event core.Event) ([]byte, error) {
	encoded, err := json.Marshal(event, json.Deterministic(true))
	if err != nil {
		return nil, fmt.Errorf("encode event: %w", err)
	}
	if size := len(encoded) + 1; size > MaxEventLineBytes {
		return nil, fmt.Errorf("%w: encoded line is %d bytes; maximum is %d", ErrEventLineTooLarge, size, MaxEventLineBytes)
	}
	return append(encoded, '\n'), nil
}

// The clocks can grow while an intent waits for recovery. Reserve enough
// encoded space for any values that Append can subsequently assign.
func (store *JSONLStore) ValidatePendingEventSize(event core.Event) error {
	event.NodeID = store.NodeID
	event.Sequence = ^uint64(0)
	event.Lamport = ^uint64(0)
	_, err := EncodeJournalLine(event)
	return err
}

func (store *JSONLStore) nextSequenceLocked(ctx context.Context, path string) (uint64, error) {
	// lastSequence already covers the snapshot offset and every journal event:
	// the caller refreshed the cached state immediately before asking. Re-reading
	// the snapshot here decoded the whole compacted library on every append.
	sequence := store.lastSequence
	info, statErr := os.Stat(path)
	if errors.Is(statErr, os.ErrNotExist) {
		archived, archiveErr := store.maxArchivedSequence(store.NodeID)
		if archiveErr != nil {
			return 0, archiveErr
		}
		sequence = max(sequence, archived)
		if sequence == ^uint64(0) {
			return 0, errors.New("event sequence clock exhausted")
		}
		return sequence + 1, nil
	}
	if statErr != nil {
		return 0, fmt.Errorf("stat event journal for sequence: %w", statErr)
	}
	if index, ok := MatchingJournalIndex(path, info); ok {
		sequence = max(sequence, index.MaxSequence)
	} else {
		result, scanErr := scanJournal(ctx, path, store.NodeID, 0, nil)
		if scanErr != nil {
			return 0, scanErr
		}
		sequence = max(sequence, result.MaxSequence)
		CacheJournalScan(path, info, result)
	}
	archived, err := store.maxArchivedSequence(store.NodeID)
	if err != nil {
		return 0, err
	}
	sequence = max(sequence, archived)
	if sequence == ^uint64(0) {
		return 0, errors.New("event sequence clock exhausted")
	}
	return sequence + 1, nil
}

func (store *JSONLStore) maxArchivedSequence(nodeID string) (uint64, error) {
	archiveDir := filepath.Join(store.RootDir, EventsDirName, journalArchiveDirName, nodeID)
	entries, err := os.ReadDir(archiveDir)
	if errors.Is(err, os.ErrNotExist) {
		return 0, nil
	}
	if err != nil {
		return 0, fmt.Errorf("read journal archive: %w", err)
	}
	var sequence uint64
	for _, entry := range entries {
		if entry.IsDir() || filepath.Ext(entry.Name()) != JournalFileExt {
			continue
		}
		file, err := os.Open(filepath.Join(archiveDir, entry.Name()))
		if err != nil {
			return 0, fmt.Errorf("open archived event journal: %w", err)
		}
		scanner := bufio.NewScanner(file)
		scanner.Buffer(make([]byte, 64*1024), 16*1024*1024)
		for scanner.Scan() {
			var event core.Event
			if err := json.Unmarshal(scanner.Bytes(), &event); err != nil {
				continue
			}
			if event.NodeID == nodeID && event.Sequence > sequence {
				sequence = event.Sequence
			}
		}
		scanErr := scanner.Err()
		closeErr := file.Close()
		if scanErr != nil {
			return 0, fmt.Errorf("scan archived event journal: %w", scanErr)
		}
		if closeErr != nil {
			return 0, fmt.Errorf("close archived event journal: %w", closeErr)
		}
	}
	return sequence, nil
}

// RefreshCache replays the journals only when the files behind the cached state
// changed, and otherwise returns at the cost of a few stats. Mutations call it
// before touching the store so they see a peer's events without replaying the
// whole library on every progress tick. A cache that cannot be validated is
// dropped instead of trusted.
func (store *JSONLStore) RefreshCache() {
	store.mu.Lock()
	defer store.mu.Unlock()
	if err := store.refreshStateLocked(context.Background()); err != nil {
		store.invalidateLocked()
	}
}

func (store *JSONLStore) InvalidateCache() {
	store.mu.Lock()
	defer store.mu.Unlock()
	store.invalidateLocked()
}

func (store *JSONLStore) invalidateLocked() {
	store.CachedState = nil
	store.cachedRevision = ""
	store.cachedGeneration = ""
	store.maxLamport = 0
	store.lastSequence = 0
}

func (store *JSONLStore) observeEvent(event core.Event) {
	store.maxLamport = max(store.maxLamport, event.Lamport)
	if event.NodeID == store.NodeID {
		store.lastSequence = max(store.lastSequence, event.Sequence)
	}
}

func (store *JSONLStore) SkippedEventCount() uint64 {
	store.mu.RLock()
	defer store.mu.RUnlock()
	return store.skippedEvents
}

func (store *JSONLStore) journalPath(nodeID string) string {
	return filepath.Join(store.RootDir, EventsDirName, nodeID+JournalFileExt)
}

func readLastByte(path string, size int64) byte {
	if size <= 0 {
		return 0
	}
	file, err := os.Open(path)
	if err != nil {
		return 0
	}
	defer func() { _ = file.Close() }()
	last := []byte{0}
	if _, err := file.ReadAt(last, size-1); err != nil {
		return 0
	}
	return last[0]
}
