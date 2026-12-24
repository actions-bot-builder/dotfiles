// watch_orders.json read/modify/write under a file lock.

package watchorder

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
	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	storage "github.com/actions-bot-builder/dotfiles/watchlistd/storage"
)

var WatchOrderFileMu core.WatchlistMutex

const (
	WatchOrdersFilename       = "watch_orders.json"
	watchOrderTimestampLayout = "2006-01-02T15:04:05.000Z"
)

func WatchOrdersFilePath(baseDir string) string {
	if strings.TrimSpace(baseDir) == "" {
		baseDir = core.GetBaseDir()
	}
	return filepath.Join(baseDir, WatchOrdersFilename)
}

// Lock file beside watch_orders.json. Only read-modify-write paths take it; a
// plain read does not.
func WatchOrdersLockPath(baseDir string) string {
	return WatchOrdersFilePath(baseDir) + ".lock"
}

// A failed lock must fail the save; writing anyway loses the other writer's edits.
func LockWatchOrders(baseDir string) (func(), error) {
	// Take the storage root first, matching the order used by the Git watcher and
	// item mutations. This keeps Git working-tree operations from racing the
	// watch-orders read/modify/write.
	unlockStorage, ok := core.LockStorageFilesAt(baseDir)
	if !ok {
		slog.Warn("Watchlist: storage lock unavailable, refusing watch-orders save",
			"path", baseDir)
		return nil, core.ErrStorageUnlocked
	}
	if filepath.Clean(baseDir) == filepath.Clean(core.GetBaseDir()) {
		pending, err := storage.ReadPendingPatch()
		if err == nil && pending != nil && pending.LinkedRow != nil {
			storage.RefreshMutationCache()
			err = storage.RecoverPendingPatchLocked()
		}
		if err != nil {
			unlockStorage()
			return nil, fmt.Errorf("recover pending linked mark before changing watch orders: %w", err)
		}
	}
	unlock, err := LockWatchOrdersFile(baseDir)
	if err != nil {
		unlockStorage()
		return nil, err
	}
	return func() {
		unlock()
		unlockStorage()
	}, nil
}

func LockWatchOrdersFile(baseDir string) (func(), error) {
	unlock, err := filelock.LockPaths(WatchOrdersLockPath(baseDir))
	if err != nil {
		slog.Warn("Watchlist: watch orders lock unavailable, refusing save",
			"path", WatchOrdersLockPath(baseDir), "error", err)
		return nil, fmt.Errorf("lock watch orders: %w", err)
	}
	return unlock, nil
}

func LoadWatchOrders(baseDir string) (map[string]WatchOrderRecord, error) {
	WatchOrderFileMu.Lock()
	defer WatchOrderFileMu.Unlock()
	return LoadWatchOrdersLocked(baseDir)
}

func LoadWatchOrdersLocked(baseDir string) (map[string]WatchOrderRecord, error) {
	path := WatchOrdersFilePath(baseDir)
	data, err := os.ReadFile(path)
	if errors.Is(err, os.ErrNotExist) {
		return make(map[string]WatchOrderRecord), nil
	}
	if err != nil {
		return nil, fmt.Errorf("read watch orders file: %w", err)
	}
	var container WatchOrdersContainer
	if err := json.Unmarshal(data, &container); err != nil {
		return nil, fmt.Errorf("decode watch orders file: %w", err)
	}
	if container.Orders == nil {
		return nil, fmt.Errorf("decode watch orders file: missing orders object")
	}
	// Duplicates can already be on disk, so prune on read too.
	pruned, err := PruneDuplicateWatchOrders(container.Orders)
	if err != nil {
		return nil, fmt.Errorf("reconcile duplicate watch orders: %w", err)
	}
	return pruned, nil
}

// ReplaceWatchOrders replaces the complete set of watch-order records.
// Callers must supply the authoritative full map; incremental edits should use
// SaveWatchOrderRecordMerging instead.
func ReplaceWatchOrders(baseDir string, orders map[string]WatchOrderRecord) error {
	unlock, err := LockWatchOrders(baseDir)
	if err != nil {
		return err
	}
	defer unlock()
	WatchOrderFileMu.Lock()
	defer WatchOrderFileMu.Unlock()
	return SaveWatchOrdersLocked(baseDir, orders)
}

func SaveWatchOrdersLocked(baseDir string, orders map[string]WatchOrderRecord) error {
	path := WatchOrdersFilePath(baseDir)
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
		var stored WatchOrdersContainer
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
	if err := core.WriteFileAtomicInDir(path, append(data, '\n'), 0o755, 0o644); err != nil {
		return err
	}
	// watch_orders.json is not in the event journal; SSE subscribers recompute
	// the decorated revision after this coalesced change notification.
	core.GlobalHub.Broadcast()
	return nil
}

// Excludes last_checked_at: it is per-machine, and a no-op refresh must not
// rewrite the shared file.
func WatchOrderContentEqual(left, right WatchOrderRecord) bool {
	left.LastCheckedAt = nil
	right.LastCheckedAt = nil
	leftJSON, err := core.MarshalIndentFour(CanonicalWatchOrders(map[string]WatchOrderRecord{"r": left}), json.Deterministic(true))
	if err != nil {
		return false
	}
	rightJSON, err := core.MarshalIndentFour(CanonicalWatchOrders(map[string]WatchOrderRecord{"r": right}), json.Deterministic(true))
	if err != nil {
		return false
	}
	return bytes.Equal(leftJSON, rightJSON)
}

// Preserves the canonical key order and optional fields of watch_orders.json; drift rewrites the file.
func CanonicalWatchOrders(orders map[string]WatchOrderRecord) map[string]any {
	canonical := make(map[string]any, len(orders))
	for key, record := range orders {
		entryFields := watchOrderEntryJSONStructFields
		recordFields := watchOrderRecordJSONStructFields
		items := make([]any, 0, len(record.Items))
		for _, entry := range record.Items {
			item := map[string]any{
				entryFields.Key("ID"):       strconv.FormatUint(uint64(entry.ID), 10),
				entryFields.Key("IDMal"):    strconv.FormatUint(uint64(entry.IDMal), 10),
				entryFields.Key("Episodes"): entry.Episodes,
				entryFields.Key("Section"):  string(entry.Section),
				entryFields.Key("AnchorID"): strconv.FormatUint(uint64(entry.AnchorID), 10),
				entryFields.Key("IsNew"):    entry.IsNew,
			}
			if entry.Seen {
				item[entryFields.Key("Seen")] = true
			}
			for field, value := range map[string]string{
				entryFields.Key("TitleRomaji"):       entry.TitleRomaji,
				entryFields.Key("TitleEnglish"):      entry.TitleEnglish,
				entryFields.Key("SiteURL"):           entry.SiteURL,
				entryFields.Key("Format"):            string(entry.Format),
				entryFields.Key("Status"):            string(entry.Status),
				entryFields.Key("StartDate"):         entry.StartDate,
				entryFields.Key("CoverImage"):        entry.CoverImage,
				entryFields.Key("LinkedWatchlistID"): entry.LinkedWatchlistID,
			} {
				if value != "" {
					item[field] = value
				}
			}
			items = append(items, item)
		}
		recordJSON := map[string]any{
			recordFields.Key("AniListID"):   strconv.FormatUint(uint64(record.AniListID), 10),
			recordFields.Key("WatchlistID"): record.WatchlistID,
			recordFields.Key("Title"):       record.Title,
			recordFields.Key("Items"):       items,
		}
		if len(record.Overrides) > 0 {
			recordJSON[recordFields.Key("Overrides")] = record.Overrides
		}
		if record.ManualOrder {
			recordJSON[recordFields.Key("ManualOrder")] = true
		}
		if record.LastCheckedAt != nil {
			recordJSON[recordFields.Key("LastCheckedAt")] = record.LastCheckedAt.UTC().Format(watchOrderTimestampLayout)
		}
		canonical[key] = recordJSON
	}
	return map[string]any{watchOrdersFieldName: canonical}
}

func RecordKey(record WatchOrderRecord) string {
	if strings.TrimSpace(record.WatchlistID) != "" {
		return core.CleanID(record.WatchlistID)
	}
	return fmt.Sprintf("%s%d", core.ProviderPrefixAniList, record.AniListID)
}

// Also matches a title-only record left by an older build beside the same item.
func SameWatchOrderShow(left, right WatchOrderRecord) bool {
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
		if AnyTitleMatches(clean, entry.TitleEnglish, entry.TitleRomaji) {
			return true
		}
	}
	return false
}

func AnyTitleMatches(title string, candidates ...string) bool {
	for _, candidate := range candidates {
		if strings.TrimSpace(candidate) == "" {
			continue
		}
		if core.NameMatchesTitle(candidate, title) || core.NameMatchesTitle(title, candidate) {
			return true
		}
	}
	return false
}

// Keeps the record key; the stored title also matches a renamed watchlist item.
func WatchOrderRecordForTitle(record WatchOrderRecord, title string) (WatchOrderRecord, bool) {
	if RecordMatchesTitle(record, title) || RecordMatchesTitle(record, record.Title) {
		return record, false
	}
	return WatchOrderRecord{WatchlistID: record.WatchlistID, Title: record.Title}, true
}

// watchOrderForItem is the record that belongs to the item. A record filed for
// the same id under another show's title is rejected: it must not decide this
// item's seasons or airing state.
func watchOrderForItem(orders map[string]WatchOrderRecord, item core.MediaItem) (WatchOrderRecord, bool) {
	record, _, found := FindWatchOrderRecord(orders, item.ID, 0, item.Title)
	if !found {
		return WatchOrderRecord{}, false
	}
	if _, unrelated := WatchOrderRecordForTitle(record, item.Title); unrelated {
		return WatchOrderRecord{}, false
	}
	return record, true
}

func FindWatchOrderRecord(orders map[string]WatchOrderRecord, watchlistID string, anilistID uint64, title string) (WatchOrderRecord, string, bool) {
	cleanWlID := core.CleanID(watchlistID)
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
func CompareNodes(left, right WatchOrderNode) int {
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

// watchOrderLookupKey keys the per-show lookup throttle by watchlist item and
// title, so a renamed item may be searched again while repeated opens of the
// same title are throttled.
func WatchOrderLookupKey(watchlistID, title string) string {
	cleanTitle := core.CleanID(title)
	if id := strings.TrimSpace(watchlistID); id != "" {
		return core.CleanID(id) + "|" + cleanTitle
	}
	return "title|" + cleanTitle
}

func validWatchOrderSection(value string) bool {
	switch WatchOrderSection(value) {
	case WatchOrderSectionMain, WatchOrderSectionSideStory, WatchOrderSectionAlternative,
		WatchOrderSectionSummary, WatchOrderSectionReading:
		return true
	}
	return false
}
