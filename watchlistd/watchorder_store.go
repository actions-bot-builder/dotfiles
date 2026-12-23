// watch_orders.json read/modify/write under a file lock.

package watchlist

import (
	"bytes"
	"cmp"
	"encoding/json/v2"
	"errors"
	"fmt"
	"log/slog"
	"os"
	"path/filepath"
	"reflect"
	"strconv"
	"strings"
	"time"

	"github.com/actions-bot-builder/dotfiles/libs/go-common/filelock"
)

var watchOrderFileMu watchlistMutex

const (
	watchOrdersFilename       = "watch_orders.json"
	watchOrderTimestampLayout = "2006-01-02T15:04:05.000Z"
)

func watchOrdersFilePath(baseDir string) string {
	if strings.TrimSpace(baseDir) == "" {
		baseDir = getBaseDir()
	}
	return filepath.Join(baseDir, watchOrdersFilename)
}

// Lock file beside watch_orders.json. Only read-modify-write paths take it; a
// plain read does not.
func watchOrdersLockPath(baseDir string) string {
	return watchOrdersFilePath(baseDir) + ".lock"
}

// A failed lock must fail the save; writing anyway loses the other writer's edits.
func lockWatchOrders(baseDir string) (func(), error) {
	// Take the storage root first, matching the order used by the Git watcher and
	// item mutations. This keeps Git working-tree operations from racing the
	// watch-orders read/modify/write.
	unlockStorage, ok := lockStorageFilesAt(baseDir)
	if !ok {
		slog.Warn("Watchlist: storage lock unavailable, refusing watch-orders save",
			"path", baseDir)
		return nil, errStorageUnlocked
	}
	if filepath.Clean(baseDir) == filepath.Clean(getBaseDir()) {
		pending, err := readPendingPatch()
		if err == nil && pending != nil && pending.LinkedRow != nil {
			refreshMutationCache()
			err = recoverPendingPatchLocked()
		}
		if err != nil {
			unlockStorage()
			return nil, fmt.Errorf("recover pending linked mark before changing watch orders: %w", err)
		}
	}
	unlock, err := lockWatchOrdersFile(baseDir)
	if err != nil {
		unlockStorage()
		return nil, err
	}
	return func() {
		unlock()
		unlockStorage()
	}, nil
}

func lockWatchOrdersFile(baseDir string) (func(), error) {
	unlock, err := filelock.LockPaths(watchOrdersLockPath(baseDir))
	if err != nil {
		slog.Warn("Watchlist: watch orders lock unavailable, refusing save",
			"path", watchOrdersLockPath(baseDir), "error", err)
		return nil, fmt.Errorf("lock watch orders: %w", err)
	}
	return unlock, nil
}

func LoadWatchOrders(baseDir string) (map[string]WatchOrderRecord, error) {
	watchOrderFileMu.Lock()
	defer watchOrderFileMu.Unlock()
	return loadWatchOrdersLocked(baseDir)
}

func loadWatchOrdersLocked(baseDir string) (map[string]WatchOrderRecord, error) {
	path := watchOrdersFilePath(baseDir)
	data, err := os.ReadFile(path)
	if errors.Is(err, os.ErrNotExist) {
		return make(map[string]WatchOrderRecord), nil
	}
	if err != nil {
		return nil, fmt.Errorf("read watch orders file: %w", err)
	}
	var container watchOrdersContainer
	if err := json.Unmarshal(data, &container); err != nil {
		return nil, fmt.Errorf("decode watch orders file: %w", err)
	}
	if container.Orders == nil {
		return nil, fmt.Errorf("decode watch orders file: missing orders object")
	}
	// Duplicates can already be on disk, so prune on read too.
	pruned, err := pruneDuplicateWatchOrders(container.Orders)
	if err != nil {
		return nil, fmt.Errorf("reconcile duplicate watch orders: %w", err)
	}
	return pruned, nil
}

// ReplaceWatchOrders replaces the complete set of watch-order records.
// Callers must supply the authoritative full map; incremental edits should use
// SaveWatchOrderRecordMerging instead.
func ReplaceWatchOrders(baseDir string, orders map[string]WatchOrderRecord) error {
	unlock, err := lockWatchOrders(baseDir)
	if err != nil {
		return err
	}
	defer unlock()
	watchOrderFileMu.Lock()
	defer watchOrderFileMu.Unlock()
	return saveWatchOrdersLocked(baseDir, orders)
}

func saveWatchOrdersLocked(baseDir string, orders map[string]WatchOrderRecord) error {
	path := watchOrdersFilePath(baseDir)
	var existing []byte
	hasExisting := false
	if current, readErr := os.ReadFile(path); readErr == nil {
		// The raw document is merged below so fields this build does not know
		// survive edits to known watch-order fields.
		existing = current
		hasExisting = true
	} else if !errors.Is(readErr, os.ErrNotExist) {
		return fmt.Errorf("read existing watch orders before save: %w", readErr)
	}
	if hasExisting {
		var stored watchOrdersContainer
		if err := json.Unmarshal(existing, &stored); err != nil {
			return fmt.Errorf("decode existing watch orders before save: %w", err)
		}
		if stored.Orders == nil {
			return fmt.Errorf("decode existing watch orders before save: missing orders object")
		}
		normalized, err := normalizedWatchOrderRecords(orders)
		if err != nil {
			return err
		}
		if reflect.DeepEqual(stored.Orders, normalized) {
			return nil
		}
	}
	data, err := marshalWatchOrders(existing, hasExisting, orders)
	if err != nil {
		return fmt.Errorf("encode watch orders: %w", err)
	}
	// A no-op write would wake the watcher and commit nothing.
	if current, readErr := os.ReadFile(path); readErr == nil && bytes.Equal(current, append(data, '\n')) {
		return nil
	}
	if err := writeFileAtomicInDir(path, append(data, '\n'), 0o755, 0o644); err != nil {
		return err
	}
	// watch_orders.json is not in the event journal; SSE subscribers recompute
	// the decorated revision after this coalesced change notification.
	GlobalHub.Broadcast()
	return nil
}

// Excludes last_checked_at: it is per-machine, and a no-op refresh must not
// rewrite the shared file.
func watchOrderContentEqual(left, right WatchOrderRecord) bool {
	left.LastCheckedAt = nil
	right.LastCheckedAt = nil
	leftJSON, err := marshalIndentFour(canonicalWatchOrders(map[string]WatchOrderRecord{"r": left}), json.Deterministic(true))
	if err != nil {
		return false
	}
	rightJSON, err := marshalIndentFour(canonicalWatchOrders(map[string]WatchOrderRecord{"r": right}), json.Deterministic(true))
	if err != nil {
		return false
	}
	return bytes.Equal(leftJSON, rightJSON)
}

// Preserves the canonical key order and optional fields of watch_orders.json; drift rewrites the file.
func canonicalWatchOrders(orders map[string]WatchOrderRecord) map[string]any {
	canonical := make(map[string]any, len(orders))
	for key, record := range orders {
		entryFields := watchOrderEntryJSONStructFields
		recordFields := watchOrderRecordJSONStructFields
		items := make([]any, 0, len(record.Items))
		for _, entry := range record.Items {
			item := map[string]any{
				entryFields.key("ID"):       strconv.FormatUint(uint64(entry.ID), 10),
				entryFields.key("IDMal"):    strconv.FormatUint(uint64(entry.IDMal), 10),
				entryFields.key("Episodes"): entry.Episodes,
				entryFields.key("Section"):  string(entry.Section),
				entryFields.key("AnchorID"): strconv.FormatUint(uint64(entry.AnchorID), 10),
				entryFields.key("IsNew"):    entry.IsNew,
			}
			if entry.Seen {
				item[entryFields.key("Seen")] = true
			}
			for field, value := range map[string]string{
				entryFields.key("TitleRomaji"):       entry.TitleRomaji,
				entryFields.key("TitleEnglish"):      entry.TitleEnglish,
				entryFields.key("SiteURL"):           entry.SiteURL,
				entryFields.key("Format"):            string(entry.Format),
				entryFields.key("Status"):            string(entry.Status),
				entryFields.key("StartDate"):         entry.StartDate,
				entryFields.key("CoverImage"):        entry.CoverImage,
				entryFields.key("LinkedWatchlistID"): entry.LinkedWatchlistID,
			} {
				if value != "" {
					item[field] = value
				}
			}
			items = append(items, item)
		}
		recordJSON := map[string]any{
			recordFields.key("AniListID"):   strconv.FormatUint(uint64(record.AniListID), 10),
			recordFields.key("WatchlistID"): record.WatchlistID,
			recordFields.key("Title"):       record.Title,
			recordFields.key("Items"):       items,
		}
		if len(record.Overrides) > 0 {
			recordJSON[recordFields.key("Overrides")] = record.Overrides
		}
		if record.ManualOrder {
			recordJSON[recordFields.key("ManualOrder")] = true
		}
		if record.LastCheckedAt != nil {
			recordJSON[recordFields.key("LastCheckedAt")] = record.LastCheckedAt.UTC().Format(watchOrderTimestampLayout)
		}
		canonical[key] = recordJSON
	}
	return map[string]any{watchOrdersFieldName: canonical}
}

func recordKey(record WatchOrderRecord) string {
	if strings.TrimSpace(record.WatchlistID) != "" {
		return cleanID(record.WatchlistID)
	}
	return fmt.Sprintf("%s%d", providerPrefixAniList, record.AniListID)
}

// Also matches a title-only record left by an older build beside the same item.
func sameWatchOrderShow(left, right WatchOrderRecord) bool {
	leftID := strings.TrimSpace(left.WatchlistID)
	rightID := strings.TrimSpace(right.WatchlistID)
	if leftID != "" && rightID != "" {
		return strings.EqualFold(leftID, rightID)
	}
	return left.AniListID > 0 && left.AniListID == right.AniListID
}

func RecordMatchesTitle(record WatchOrderRecord, title string) bool {
	clean := strings.TrimSpace(title)
	if clean == "" || len(record.Items) == 0 {
		return true
	}
	// An explicit link allows a franchise to be attached to a differently named title.
	for _, entry := range record.Items {
		if strings.TrimSpace(entry.LinkedWatchlistID) != "" {
			return true
		}
	}
	for _, entry := range record.Items {
		if anyTitleMatches(clean, entry.TitleEnglish, entry.TitleRomaji) {
			return true
		}
	}
	return false
}

func anyTitleMatches(title string, candidates ...string) bool {
	for _, candidate := range candidates {
		if strings.TrimSpace(candidate) == "" {
			continue
		}
		if nameMatchesTitle(candidate, title) || nameMatchesTitle(title, candidate) {
			return true
		}
	}
	return false
}

// Keeps the record key; the stored title also matches a renamed watchlist item.
func watchOrderRecordForTitle(record WatchOrderRecord, title string) (WatchOrderRecord, bool) {
	if RecordMatchesTitle(record, title) || RecordMatchesTitle(record, record.Title) {
		return record, false
	}
	return WatchOrderRecord{WatchlistID: record.WatchlistID, Title: record.Title}, true
}

// watchOrderForItem is the record that belongs to the item. A record filed for
// the same id under another show's title is rejected: it must not decide this
// item's seasons or airing state.
func watchOrderForItem(orders map[string]WatchOrderRecord, item MediaItem) (WatchOrderRecord, bool) {
	record, _, found := FindWatchOrderRecord(orders, item.ID, 0, item.Title)
	if !found {
		return WatchOrderRecord{}, false
	}
	if _, unrelated := watchOrderRecordForTitle(record, item.Title); unrelated {
		return WatchOrderRecord{}, false
	}
	return record, true
}

func FindWatchOrderRecord(orders map[string]WatchOrderRecord, watchlistID string, anilistID uint64, title string) (WatchOrderRecord, string, bool) {
	cleanWlID := cleanID(watchlistID)
	cleanTitle := strings.TrimSpace(title)

	type candidate struct {
		key  string
		rec  WatchOrderRecord
		rank int
	}
	better := func(left, right candidate) bool {
		return cmp.Or(
			cmp.Compare(left.rank, right.rank),
			compareCheckedAtDesc(left.rec.LastCheckedAt, right.rec.LastCheckedAt),
			cmp.Compare(len(right.rec.Items), len(left.rec.Items)),
			strings.Compare(left.key, right.key),
		) < 0
	}
	var best candidate
	found := false
	for key, rec := range orders {
		// Provider IDs and titles can legitimately be shared by sibling
		// watchlist entries. An explicit owner is authoritative; never borrow it
		// as a fallback for another item.
		if owner := strings.TrimSpace(rec.WatchlistID); owner != "" &&
			cleanWlID != "" && !strings.EqualFold(owner, cleanWlID) {
			continue
		}
		rank := -1
		switch {
		case cleanWlID != "" && strings.EqualFold(key, cleanWlID):
			rank = 0
		case cleanWlID != "" && strings.EqualFold(strings.TrimSpace(rec.WatchlistID), cleanWlID):
			rank = 1
		case anilistID > 0 && uint64(rec.AniListID) == anilistID:
			rank = 2
		case cleanTitle != "" && strings.EqualFold(strings.TrimSpace(rec.Title), cleanTitle):
			rank = 3
		}
		if rank < 0 {
			continue
		}
		current := candidate{key: key, rec: rec, rank: rank}
		if !found || better(current, best) {
			best, found = current, true
		}
	}
	if !found {
		return WatchOrderRecord{}, "", false
	}
	return best.rec, best.key, true
}

// Freshest first; a tie resolves to the record a real AniList walk produced.
func compareCheckedAtDesc(left, right *time.Time) int {
	switch {
	case left == nil && right == nil:
		return 0
	case left == nil:
		return 1
	case right == nil:
		return -1
	}
	return right.Compare(*left)
}

// ID tie-breaker keeps output stable for identical dates and titles.
func compareNodes(left, right WatchOrderNode) int {
	if (left.StartDate != "") != (right.StartDate != "") {
		if left.StartDate != "" {
			return -1
		}
		return 1
	}
	if left.StartDate != right.StartDate {
		return strings.Compare(left.StartDate, right.StartDate)
	}
	if compared := strings.Compare(strings.ToLower(left.DisplayTitle()), strings.ToLower(right.DisplayTitle())); compared != 0 {
		return compared
	}
	return cmp.Compare(left.ID, right.ID)
}
