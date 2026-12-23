// Journal compaction: snapshot loading, replay and pruning.

package watchlist

import (
	"bytes"
	"context"
	"encoding/json/v2"
	"errors"
	"fmt"
	"log/slog"
	"maps"
	"os"
	"path/filepath"
	"slices"
	"sort"
	"time"

	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray"
	"github.com/samber/lo"
)

const (
	SnapshotSchemaVersion         = 2
	DefaultCompactionSize         = 500
	journalArchiveTimestampLayout = "20060102T150405.000000000"
	eventsDirName                 = "events"
	journalArchiveDirName         = "archive"
	journalFileExt                = ".jsonl"
	snapshotRecoveryDirName       = "snapshot-recovery"
)

// DATA CONTRACT: compacted_offsets are deletion bookmarks; an offset past an event
// that did not apply removes it from every future load. Bump SnapshotSchemaVersion
// instead of reinterpreting fields.
type Snapshot struct {
	SnapshotID       string            `json:"snapshot_id"`
	SchemaVersion    int               `json:"schema_version"`
	Timestamp        string            `json:"timestamp"`
	Lamport          uint64            `json:"lamport"`
	CompactedOffsets map[string]uint64 `json:"compacted_offsets"`
	Items            []MediaItem       `json:"items"`
	Trash            []MediaItem       `json:"trash"`
	Ignored          []string          `json:"ignored"`
	CustomOrder      []string          `json:"custom_order"`
	// Keep receipts across compactions so a PATCH can be deduplicated for as
	// long as its retry is still on disk in a client outbox.
	OperationReceipts map[string]string         `json:"operation_receipts,omitzero"`
	TagSuppressions   map[string][]string       `json:"tag_suppressions,omitzero"`
	ManualMetadata    map[string]manualMetadata `json:"manual_metadata,omitzero"`

	// Set by readSnapshot when the stored document carries members this build
	// would drop. Compaction must refuse rather than erase them.
	unknownFields string
}

// LoadState returns a deep copy callers may mutate; per-request reads should use
// ViewState.
func (store *JSONLStore) LoadState(ctx context.Context) (WatchlistState, error) {
	store.mu.RLock()
	if store.cachedState != nil {
		state := cloneWatchlistState(*store.cachedState)
		store.mu.RUnlock()
		return state, nil
	}
	store.mu.RUnlock()

	store.mu.Lock()
	defer store.mu.Unlock()
	if store.cachedState != nil {
		return cloneWatchlistState(*store.cachedState), nil
	}
	state, err := store.loadStateLocked(ctx)
	if err != nil {
		return WatchlistState{}, err
	}
	return cloneWatchlistState(state), nil
}

// LoadStateAndRevision returns state and revision from the same load, so a
// client can poll exactly the revision it just rendered.
func (store *JSONLStore) LoadStateAndRevision(ctx context.Context) (WatchlistState, string, error) {
	store.mu.Lock()
	defer store.mu.Unlock()
	if store.cachedState == nil {
		if _, err := store.loadStateLocked(ctx); err != nil {
			return WatchlistState{}, "", err
		}
	}
	return cloneWatchlistState(*store.cachedState), store.cachedRevision, nil
}

func (store *JSONLStore) loadStateLocked(ctx context.Context) (WatchlistState, error) {
	// Captured before the replay: a write that lands while the journals are
	// being read leaves this stamp stale, so the next writer replays again
	// instead of trusting a state that may have missed that write.
	generation, generationErr := store.diskGeneration()
	snapshot, err := store.readSnapshot(ctx)
	if err != nil {
		return WatchlistState{}, err
	}
	events, err := store.loadJournalsLocked(ctx, snapshot.CompactedOffsets)
	if err != nil {
		return WatchlistState{}, err
	}
	if snapshot.ManualMetadata == nil && len(snapshot.OperationReceipts) > 0 {
		all, err := store.loadJournalsLocked(ctx, nil)
		if err != nil {
			return WatchlistState{}, err
		}
		recoverSnapshotManualMetadata(&snapshot, all)
	}
	state := stateFromSnapshot(snapshot)
	store.maxLamport = snapshot.Lamport
	store.lastSequence = snapshot.CompactedOffsets[store.nodeID]
	remaining := eventsAfterOffsets(events, snapshot.CompactedOffsets)
	ambiguous := hasAmbiguousCompactedCoverage(events, snapshot.CompactedOffsets)
	outOfOrder := snapshotHasCompactedEvents(snapshot) && !eventsFitAfterSnapshot(remaining, snapshot)
	if ambiguous || outOfOrder {
		if ambiguous {
			slog.Warn("Watchlist snapshot offset is ambiguous for duplicated event sequences; rebuilding state from all journals")
		} else {
			slog.Warn("Watchlist events sort before the snapshot coverage; rebuilding state from all journals", "snapshot_lamport", snapshot.Lamport)
		}
		allEvents, loadErr := store.loadJournalsLocked(ctx, nil)
		if loadErr != nil {
			return WatchlistState{}, loadErr
		}
		events = allEvents
		if compactedOffsetsAreJournalCovered(events, snapshot.CompactedOffsets) {
			state = emptyWatchlistState()
			remaining = events
		} else {
			slog.Warn("Watchlist snapshot events are not all present in the journals; keeping snapshot state",
				"compacted_offsets", snapshot.CompactedOffsets)
			remaining = eventsAfterOffsets(events, snapshot.CompactedOffsets)
		}
	}
	skippedEvents := store.journalCorruptLines
	remaining = reportStaleSnapshotEvents(remaining, snapshot, &skippedEvents)
	for _, event := range events {
		store.observeEvent(event)
	}
	replaySkipped := replayEventsIntoState(&state, remaining)
	skippedEvents += replaySkipped
	if integritySkipped := store.journalCorruptLines + replaySkipped; integritySkipped > 0 {
		store.reportStorageIssue(ctx, jobJournalReplay, fmt.Errorf(
			"watchlist journal replay skipped %d corrupt or unappliable event(s); inspect events/ and event recovery logs",
			integritySkipped))
	}
	if err := ensureRecoverableState(store.rootDir, len(events), skippedEvents); err != nil {
		store.invalidateLocked()
		return WatchlistState{}, err
	}
	if metadata, err := store.readDerivedMetadataDocument(ctx); err == nil {
		if mergeReplicatedTagSuppressions(&metadata, state.TagSuppressions) {
			if writeErr := writeDerivedMetadataDocument(store.rootDir, metadata); writeErr != nil {
				slog.Warn("Failed to reconcile replicated tag suppressions", "error", writeErr)
				store.reportStorageIssue(ctx, jobMetadataIntegrity,
					fmt.Errorf("failed to reconcile replicated tag suppressions in TVMaze metadata: %w", writeErr))
			}
		}
		applyDerivedMetadataToState(&state, metadata.entries, watchOrderOwnedSeasons(store.rootDir))
	} else {
		slog.Warn("Ignoring unreadable TVMaze metadata sidecar", "error", err)
	}
	// Playback lives in history/<host>.json; overlay the merged record.
	applyWatchHistoryToState(&state, MergedWatchHistory(store.rootDir))
	store.cachedState = &state
	store.skippedEvents = skippedEvents
	store.cachedRevision = revisionForState(state)
	if generationErr == nil {
		store.cachedGeneration = generation
	} else {
		store.cachedGeneration = ""
	}
	return state, nil
}

func (store *JSONLStore) Revision(ctx context.Context) (string, error) {
	store.mu.Lock()
	defer store.mu.Unlock()
	if store.cachedState != nil && store.cachedRevision != "" {
		return store.cachedRevision, nil
	}
	_, err := store.loadStateLocked(ctx)
	if err != nil {
		return "", err
	}
	return store.cachedRevision, nil
}

func (store *JSONLStore) Compact(ctx context.Context, isMaster bool, threshold int) (bool, error) {
	if !isMaster {
		return false, nil
	}
	if err := checkMasterPublication(ctx); err != nil {
		return false, err
	}
	if threshold <= 0 {
		threshold = DefaultCompactionSize
	}

	store.mu.Lock()
	defer store.mu.Unlock()
	releaseJournalLock, err := acquireWatchlistLock(filepath.Dir(store.journalPath(store.nodeID)))
	if err != nil {
		return false, fmt.Errorf("lock local journal for compaction: %w", err)
	}
	defer releaseJournalLock()
	snapshot, err := store.readSnapshot(ctx)
	if err != nil {
		return false, err
	}
	events, err := store.loadJournalsLocked(ctx, nil)
	if err != nil {
		return false, err
	}
	decision, ok := planCompaction(events, snapshot, threshold)
	if !ok {
		return false, nil
	}

	var state WatchlistState
	var replayable []Event
	baseOffsets := snapshot.CompactedOffsets
	baseLamport := snapshot.Lamport
	if decision.rebuild {
		state = emptyWatchlistState()
		replayable = events
		baseOffsets = map[string]uint64{}
		baseLamport = 0
	} else {
		recoverSnapshotManualMetadata(&snapshot, events)
		state = stateFromSnapshot(snapshot)
		replayable = decision.uncompacted
	}
	// Typed reconstruction would erase members a newer build wrote. The plan's
	// safe fallback is to stop compacting: journals still hold the full event.
	if snapshot.unknownFields != "" {
		slog.Warn("Refusing to compact: snapshot carries fields this build would drop",
			"field", snapshot.unknownFields)
		return false, nil
	}
	for _, event := range replayable {
		if field := eventUnknownField(event); field != "" {
			slog.Warn("Refusing to compact: journal event carries data this build would drop",
				"event", event.ID, "field", field)
			return false, nil
		}
	}
	skipped, refused := replayEventsIntoStateDetailed(&state, replayable)
	skippedEvents := skipped + store.journalCorruptLines
	if integritySkipped := skipped + store.journalCorruptLines; integritySkipped > 0 {
		store.reportStorageIssue(ctx, jobJournalReplay, fmt.Errorf(
			"watchlist journal replay skipped %d corrupt or unappliable event(s); inspect events/ and event recovery logs",
			integritySkipped))
	}
	if err := ensureRecoverableState(store.rootDir, len(events), skippedEvents); err != nil {
		return false, err
	}
	if metadata, err := store.readDerivedMetadataDocument(ctx); err == nil {
		// Regular loads reconcile the mirror. Compaction only publishes the snapshot.
		mergeReplicatedTagSuppressions(&metadata, state.TagSuppressions)
		applyDerivedMetadataToState(&state, metadata.entries, watchOrderOwnedSeasons(store.rootDir))
	} else {
		slog.Warn("Ignoring unreadable TVMaze metadata sidecar during compaction", "error", err)
	}

	// Playback is reloaded from history/<host>.json and must not be persisted here.
	clearPlaybackHistory(&state)
	updated := snapshotFromState(state)
	updated.SnapshotID = revisionForState(state)
	if previousRevision := revisionForState(stateFromSnapshot(snapshot)); previousRevision == updated.SnapshotID {
		updated.Timestamp = snapshot.Timestamp
	}
	updated.CompactedOffsets = advanceCompactedOffsets(baseOffsets, replayable, refused)
	updated.Lamport = baseLamport
	for _, event := range replayable {
		if _, refailed := refused[event.ID]; refailed {
			continue
		}
		if event.Lamport > updated.Lamport {
			updated.Lamport = event.Lamport
		}
	}
	if err := checkLocalMasterPublication(ctx); err != nil {
		return false, err
	}
	if err := writeSnapshot(store.rootDir, updated); err != nil {
		return false, err
	}
	// The journals stay untouched on purpose: see loadStateLocked.
	applyWatchHistoryToState(&state, MergedWatchHistory(store.rootDir))
	store.cachedState = &state
	store.skippedEvents = skippedEvents
	store.maxLamport = updated.Lamport
	store.lastSequence = updated.CompactedOffsets[store.nodeID]
	for _, event := range replayable {
		store.observeEvent(event)
	}
	// The overlay changed the state the snapshot id came from; recompute the revision.
	store.cachedRevision = revisionForState(state)
	// The snapshot write changed the files the cache is validated against.
	if generation, err := store.diskGeneration(); err == nil {
		store.cachedGeneration = generation
	} else {
		store.cachedGeneration = ""
	}
	return true, nil
}

// compactionDecision distinguishes the two safe ways to compact: replay the
// events past the snapshot offsets, or rebuild the snapshot from every journal
// event because the offsets no longer prove coverage.
type compactionDecision struct {
	rebuild     bool
	uncompacted []Event
}

// planCompaction reports whether compaction may run and how. It refuses rather
// than advancing an offset past an event the snapshot does not cover.
func planCompaction(events []Event, snapshot Snapshot, threshold int) (compactionDecision, bool) {
	ambiguousCoverage := hasAmbiguousCompactedCoverage(events, snapshot.CompactedOffsets)
	uncompacted := eventsAfterOffsets(events, snapshot.CompactedOffsets)
	outOfOrder := snapshotHasCompactedEvents(snapshot) && !eventsFitAfterSnapshot(uncompacted, snapshot)
	if !ambiguousCoverage && !outOfOrder && len(uncompacted) < threshold {
		return compactionDecision{}, false
	}
	rebuild := ambiguousCoverage || outOfOrder
	if rebuild && !compactedOffsetsAreJournalCovered(events, snapshot.CompactedOffsets) {
		slog.Warn("Refusing to compact: snapshot events are not all present in the journals")
		return compactionDecision{}, false
	}
	if !journalSequencesAreContiguous(events, snapshot.CompactedOffsets) {
		slog.Warn("Refusing to compact: journal sequence coverage has a gap")
		return compactionDecision{}, false
	}
	if rebuild {
		if ambiguousCoverage {
			slog.Warn("Watchlist journals contain ambiguous duplicated sequences; rebuilding snapshot from all events")
		} else {
			slog.Warn("Watchlist events sort before the snapshot coverage; rebuilding snapshot from all events", "snapshot_lamport", snapshot.Lamport)
		}
	}
	return compactionDecision{rebuild: rebuild, uncompacted: uncompacted}, true
}

// journalSequencesAreContiguous prevents a snapshot offset from advancing past
// a missing event. A later restored journal line must remain replayable.
func journalSequencesAreContiguous(events []Event, offsets map[string]uint64) bool {
	byNode := make(map[string][]uint64)
	for _, event := range events {
		if event.Sequence > offsets[event.NodeID] {
			byNode[event.NodeID] = append(byNode[event.NodeID], event.Sequence)
		}
	}
	for nodeID, sequences := range byNode {
		slices.Sort(sequences)
		expected := offsets[nodeID] + 1
		for _, sequence := range sequences {
			if sequence != expected {
				return false
			}
			expected++
		}
	}
	return true
}

// Moves each node offset past applied events, stopping before refused sequences.
func advanceCompactedOffsets(offsets map[string]uint64, events []Event, refused map[string]struct{}) map[string]uint64 {
	updated := lo.Assign(map[string]uint64{}, offsets)
	byNode := make(map[string][]Event)
	for _, event := range events {
		byNode[event.NodeID] = append(byNode[event.NodeID], event)
	}
	for nodeID, nodeEvents := range byNode {
		sort.Slice(nodeEvents, func(i, j int) bool {
			if nodeEvents[i].Sequence != nodeEvents[j].Sequence {
				return nodeEvents[i].Sequence < nodeEvents[j].Sequence
			}
			return nodeEvents[i].ID < nodeEvents[j].ID
		})
		offset := updated[nodeID]
		for index := 0; index < len(nodeEvents); {
			sequence := nodeEvents[index].Sequence
			groupRefused := false
			for index < len(nodeEvents) && nodeEvents[index].Sequence == sequence {
				if _, failed := refused[nodeEvents[index].ID]; failed {
					groupRefused = true
				}
				index++
			}
			if groupRefused {
				break
			}
			if sequence > offset {
				offset = sequence
			}
		}
		updated[nodeID] = offset
	}
	return updated
}

func newSnapshot() Snapshot {
	return Snapshot{
		SchemaVersion:    SnapshotSchemaVersion,
		CompactedOffsets: make(map[string]uint64),
	}
}

func hasAmbiguousCompactedCoverage(events []Event, offsets map[string]uint64) bool {
	type journalPosition struct {
		nodeID   string
		sequence uint64
	}
	seenPositions := make(map[journalPosition]struct{}, len(events))
	seenIDs := make(map[string]struct{}, len(events))
	for _, event := range events {
		if _, duplicateID := seenIDs[event.ID]; duplicateID {
			continue
		}
		seenIDs[event.ID] = struct{}{}
		position := journalPosition{nodeID: event.NodeID, sequence: event.Sequence}
		if _, seen := seenPositions[position]; !seen {
			seenPositions[position] = struct{}{}
			continue
		}
		if event.Sequence <= offsets[event.NodeID] {
			return true
		}
	}
	return false
}

func eventsAfterOffsets(events []Event, offsets map[string]uint64) []Event {
	return lo.UniqBy(lo.Filter(events, func(event Event, _ int) bool {
		return event.Sequence > offsets[event.NodeID]
	}), func(event Event) string { return event.ID })
}

// PruneJournal reads the configured election branch from its
// remote. Failure to obtain fresh evidence stops the operation.
func PruneJournal(ctx context.Context, rootDir, nodeID, leaseRepoDir string, retired bool) error {
	return pruneJournal(rootDir, nodeID, retired, func() ([]byte, error) {
		files, err := upstreamLeaseFiles(ctx, leaseRepoDir)
		if err != nil {
			return nil, err
		}
		if data, found := files[nodeID]; found {
			return data, nil
		}
		return nil, os.ErrNotExist
	})
}

func pruneJournal(rootDir, nodeID string, retired bool, readLease func() ([]byte, error)) error {
	if !validNodeID(nodeID) {
		return fmt.Errorf("invalid journal node id %q", nodeID)
	}
	eventsDir := filepath.Join(rootDir, eventsDirName)
	releaseJournalLock, err := acquireWatchlistLock(eventsDir)
	if err != nil {
		return fmt.Errorf("lock node journal for pruning: %w", err)
	}
	defer releaseJournalLock()
	snapshot, err := readSnapshot(rootDir)
	if err != nil {
		return err
	}
	journalPath := filepath.Join(rootDir, eventsDirName, nodeID+journalFileExt)
	journal, err := os.Open(journalPath)
	if errors.Is(err, os.ErrNotExist) {
		return nil
	}
	if err != nil {
		return fmt.Errorf("read node journal: %w", err)
	}
	// Validate line by line instead of loading the whole journal: a prune runs on
	// the largest journal the node has.
	defer func() { _ = journal.Close() }()
	scanner := journalScanner(journal)
	lineNumber := 0
	for scanner.Scan() {
		lineNumber++
		line := bytes.TrimSpace(scanner.Bytes())
		if len(line) == 0 {
			continue
		}
		var event Event
		if err := json.Unmarshal(line, &event); err != nil {
			return fmt.Errorf("refusing to prune journal with corrupt line %d: %w", lineNumber, err)
		}
		if event.NodeID != nodeID {
			return fmt.Errorf("refusing to prune journal containing event from node %q", event.NodeID)
		}
		if err := validateEvent(event); err != nil {
			return fmt.Errorf("refusing to prune invalid journal event on line %d: %w", lineNumber, err)
		}
		if event.Sequence > snapshot.CompactedOffsets[nodeID] {
			return fmt.Errorf("refusing to prune journal %q: sequence %d is not compacted (offset %d)", nodeID, event.Sequence, snapshot.CompactedOffsets[nodeID])
		}
	}
	if err := scanner.Err(); err != nil {
		return fmt.Errorf("read node journal: %w", err)
	}
	if data, err := readLease(); err == nil {
		var lease Lease
		if err := json.Unmarshal(data, &lease); err != nil {
			return fmt.Errorf("refusing to prune journal with unreadable lease: %w", err)
		}
		if lease.Hostname != nodeID {
			return fmt.Errorf("refusing to prune journal with mismatched lease hostname %q", lease.Hostname)
		}
		if lease.ExpiresAt.After(time.Now()) {
			return fmt.Errorf("refusing to prune active node journal %q", nodeID)
		}
	} else if errors.Is(err, os.ErrNotExist) && !retired {
		return fmt.Errorf("refusing to prune without lease evidence for %q; confirm --retired only after retiring the node", nodeID)
	} else if !errors.Is(err, os.ErrNotExist) {
		return fmt.Errorf("inspect node lease: %w", err)
	}
	archiveRoot := filepath.Join(filepath.Dir(journalPath), journalArchiveDirName)
	archiveDir := filepath.Join(archiveRoot, nodeID)
	if err := os.MkdirAll(archiveDir, 0o750); err != nil {
		return fmt.Errorf("create journal archive directory: %w", err)
	}
	archivePath, err := omnitray.UniquePath(archiveDir, time.Now().UTC().Format(journalArchiveTimestampLayout), journalFileExt)
	if err != nil {
		return fmt.Errorf("allocate journal archive path: %w", err)
	}
	if err := os.Rename(journalPath, archivePath); err != nil {
		return fmt.Errorf("archive node journal: %w", err)
	}
	return syncDirectories(archiveDir, archiveRoot, filepath.Dir(journalPath))
}

func eventsFitAfterSnapshot(events []Event, snapshot Snapshot) bool {
	return lo.EveryBy(events, func(event Event) bool { return event.Lamport > snapshot.Lamport })
}

func snapshotHasCompactedEvents(snapshot Snapshot) bool {
	return lo.SomeBy(lo.Values(snapshot.CompactedOffsets), func(offset uint64) bool { return offset > 0 })
}

func compactedOffsetsAreJournalCovered(events []Event, offsets map[string]uint64) bool {
	sequencesByNode := make(map[string]map[uint64]struct{})
	for nodeID, offset := range offsets {
		if offset > 0 {
			sequencesByNode[nodeID] = make(map[uint64]struct{})
		}
	}
	for _, event := range events {
		if sequences, ok := sequencesByNode[event.NodeID]; ok {
			sequences[event.Sequence] = struct{}{}
		}
	}
	for nodeID, sequences := range sequencesByNode {
		offset := offsets[nodeID]
		ordered := slices.Sorted(maps.Keys(sequences))
		expected := uint64(1)
		for _, sequence := range ordered {
			if sequence > expected {
				return false
			}
			if sequence == expected {
				expected++
			}
			if expected > offset {
				break
			}
		}
		if expected <= offset {
			return false
		}
	}
	return true
}

func reportStaleSnapshotEvents(events []Event, snapshot Snapshot, skipped *uint64) []Event {
	if snapshot.Lamport == 0 || snapshot.Timestamp == "" {
		return events
	}
	snapshotTime, err := time.Parse(time.RFC3339Nano, snapshot.Timestamp)
	if err != nil {
		return events
	}
	var stale uint64
	for _, event := range events {
		if event.Lamport <= snapshot.Lamport && event.Timestamp.Before(snapshotTime) {
			stale++
		}
	}
	if stale > 0 {
		*skipped += stale
		slog.Warn("Applying watchlist events with a stale Lamport clock",
			"count", stale, "snapshot_lamport", snapshot.Lamport)
	}
	return events
}
