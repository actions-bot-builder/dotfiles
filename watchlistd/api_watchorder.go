// Watch-order endpoints: fetch, patch, entry progress and anime checks.

package watchlist

import (
	"context"
	"errors"
	"fmt"
	"log/slog"
	"slices"
	"strings"
	"time"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
	"github.com/samber/lo"
)

func (server *watchlistServer) fetchOrGetWatchOrder(ctx context.Context, title string, watchlistID string, force bool) (WatchOrderRecord, error) {
	searchTitle := title
	if searchTitle == "" && watchlistID != "" {
		if item := GetItem(watchlistID); item != nil {
			searchTitle = item.Title
		}
	}
	if searchTitle == "" {
		return WatchOrderRecord{}, errors.New("title or watchlist id is required")
	}

	rec, recKey, storedUsable, err := loadWatchOrderRecordFor(watchlistID, searchTitle)
	if err != nil {
		return WatchOrderRecord{}, err
	}

	if storedWatchOrderAnswers(rec, storedUsable, force) {
		return repairWatchOrderItem(watchlistID, rec), nil
	}

	// Keep a separate daily stamp: unmatched titles have no record to hold it,
	// and forced or concurrent opens must not repeat the rate-limited graph walk.
	lookupKey := watchOrderLookupKey(watchlistID, searchTitle)
	// Serialize lookups of the same show: two cards opened together must not
	// both walk AniList before either has recorded the daily stamp.
	unlockLookup := lockWatchOrderLookup(lookupKey)
	defer unlockLookup()
	// The request this one waited behind may have just written the record and
	// the stamp this one is about to check.
	if latest, latestKey, latestUsable, loadErr := loadWatchOrderRecordFor(watchlistID, searchTitle); loadErr == nil &&
		latestUsable && len(latest.Items) > 0 {
		rec, recKey, storedUsable = latest, latestKey, true
	}
	if last, seen := GetAnimeWatchOrderChecked(lookupKey); seen &&
		time.Since(last) < AnimeWatchOrderLookupInterval {
		if len(rec.Items) > 0 {
			rec = repairWatchOrderItem(watchlistID, rec)
			return rec, nil
		}
		return WatchOrderRecord{}, fmt.Errorf(
			"%w: title %q (checked less than 24 hours ago)", errAniListTitleMissing, searchTitle)
	}

	var anilistID uint64
	if rec.AniListID > 0 {
		anilistID = uint64(rec.AniListID)
	}
	// Verify and re-resolve against the franchise title the record was built
	// with: a renamed watchlist item must not invalidate its own record.
	graphTitle := searchTitle
	if storedUsable && strings.TrimSpace(rec.Title) != "" {
		graphTitle = rec.Title
	}

	timeline, err := server.anilist().FetchWatchOrderGraph(ctx, anilistID, graphTitle)
	if err != nil {
		if errors.Is(err, errAniListTitleMissing) {
			RecordAnimeWatchOrderChecked(lookupKey, time.Now().UTC())
		}
		// AniList rate limits hard. A forced refresh must not turn a usable
		// stored record into an error for the caller.
		if len(rec.Items) > 0 {
			rec = repairWatchOrderItem(watchlistID, rec)
			return rec, nil
		}
		return WatchOrderRecord{}, err
	}

	markedAt := time.Time{}
	if item := GetItem(watchlistID); item != nil {
		markedAt = lastWatchedMarkedAt(item)
	}
	merged, _ := MergeWatchOrderTimeline(*timeline, rec, markedAt)
	merged.Title = graphTitle
	merged.WatchlistID = watchlistID
	now := time.Now().UTC()
	merged.LastCheckedAt = &now
	RecordAnimeWatchOrderChecked(lookupKey, now)

	// The AniList request can outlast a client edit; merge again under the save
	// lock so the fetched timeline cannot overwrite newer user state.
	terr := SaveWatchOrderRecordMerging(getBaseDir(), recKey, merged,
		func(stored WatchOrderRecord, found bool) WatchOrderRecord {
			if !found {
				return merged
			}
			base, unrelated := watchOrderRecordForTitle(stored, graphTitle)
			if unrelated {
				return merged
			}
			fresh, _ := MergeWatchOrderTimeline(*timeline, base, markedAt)
			fresh.Title = graphTitle
			fresh.WatchlistID = watchlistID
			// Only a record whose data changed gets a new last_checked_at, so a
			// refresh that found nothing new leaves the shared file byte-identical.
			if watchOrderContentEqual(base, fresh) {
				fresh.LastCheckedAt = base.LastCheckedAt
			} else {
				fresh.LastCheckedAt = &now
			}
			// The caller keeps serving (and repairing) the record that was
			// actually written, not the stale copy the walk started from.
			merged = fresh
			return fresh
		})
	if terr != nil {
		slog.Error("Watchlist: failed to save refreshed watch order",
			"title", graphTitle, "error", terr)
	}
	merged = repairWatchOrderItem(watchlistID, merged)
	return merged, nil
}

// storedWatchOrderAnswers reports whether the stored record can answer without
// another AniList walk. A forced refresh still collapses bursts of re-opens: a
// record checked moments ago has nothing new to fetch.
func storedWatchOrderAnswers(rec WatchOrderRecord, storedUsable, force bool) bool {
	if !storedUsable || len(rec.Items) == 0 {
		return false
	}
	if !force {
		return true
	}
	return rec.LastCheckedAt != nil && time.Since(*rec.LastCheckedAt) < 30*time.Second
}

// repairWatchOrderItem heals the item from a record that is already on disk,
// without another AniList walk. Opening the watch order card is enough to fix a
// stale season count or a premiere written by an older daemon build.
func repairWatchOrderItem(watchlistID string, record WatchOrderRecord) WatchOrderRecord {
	if strings.TrimSpace(watchlistID) == "" || len(record.Items) == 0 {
		return record
	}
	item := GetItem(watchlistID)
	if item == nil {
		return record
	}
	markedAt := lastWatchedMarkedAt(item)
	if sanitizeWatchOrderNewFlags(&record, markedAt) {
		// Re-sanitize the record as it is now under the save lock: writing the
		// copy read for this request would undo a save that landed meanwhile.
		_ = SaveWatchOrderRecordMerging(getBaseDir(), "", record,
			func(stored WatchOrderRecord, found bool) WatchOrderRecord {
				if !found {
					return record
				}
				base, unrelated := watchOrderRecordForTitle(stored, record.Title)
				if unrelated {
					return record
				}
				sanitizeWatchOrderNewFlags(&base, markedAt)
				return base
			})
	}
	before := cloneMediaItem(*item)
	if repairWatchOrderItemState(item, record) {
		if err := persistWatchOrderItemState(before, *item); err != nil {
			slog.Warn("Watchlist: could not persist watch order repair",
				"id", watchlistID, "error", err)
		}
	}
	return record
}

// loadWatchOrderRecordFor reads the stored record for a title and blanks it when
// it belongs to another show, so callers can never serve or merge it. The
// boolean reports whether the record may be trusted as this title's own.
func loadWatchOrderRecordFor(watchlistID, title string) (WatchOrderRecord, string, bool, error) {
	orders, err := LoadWatchOrders(getBaseDir())
	if err != nil {
		return WatchOrderRecord{}, "", false, err
	}
	rec, recKey, found := FindWatchOrderRecord(orders, watchlistID, 0, title)
	cleaned, unrelated := watchOrderRecordForTitle(rec, title)
	if unrelated {
		slog.Warn("Watchlist: ignoring a watch order that belongs to another show",
			"title", title)
	}
	return cleaned, recKey, found && !unrelated, nil
}

// watchOrderLookups serializes concurrent lookups per show. Without it, two
// cards opened at once read the same absent throttle stamp and both pay for a
// full AniList walk before either can record one.
var watchOrderLookups = struct {
	watchlistMutex
	locks map[string]*watchOrderLookupLock
}{locks: make(map[string]*watchOrderLookupLock)}

type watchOrderLookupLock struct {
	mu   watchlistMutex
	refs int
}

func lockWatchOrderLookup(key string) func() {
	watchOrderLookups.Lock()
	entry := watchOrderLookups.locks[key]
	if entry == nil {
		entry = &watchOrderLookupLock{}
		watchOrderLookups.locks[key] = entry
	}
	entry.refs++
	watchOrderLookups.Unlock()

	entry.mu.Lock()
	return func() {
		entry.mu.Unlock()
		watchOrderLookups.Lock()
		entry.refs--
		if entry.refs == 0 {
			delete(watchOrderLookups.locks, key)
		}
		watchOrderLookups.Unlock()
	}
}

// watchOrderLookupKey keys the per-show lookup throttle by watchlist item and
// title, so a renamed item may be searched again while repeated opens of the
// same title are throttled.
func watchOrderLookupKey(watchlistID, title string) string {
	cleanTitle := cleanID(title)
	if id := strings.TrimSpace(watchlistID); id != "" {
		return cleanID(id) + "|" + cleanTitle
	}
	return "title|" + cleanTitle
}

func (server *watchlistServer) GetWatchOrder(_ context.Context, request watchlistapi.GetWatchOrderRequestObject) (watchlistapi.GetWatchOrderResponseObject, error) {
	ctx, cancel := server.jobContext(5 * time.Minute)
	defer cancel()
	rec, err := server.fetchOrGetWatchOrder(ctx, lo.FromPtr(request.Params.Title), lo.FromPtr(request.Params.Id), lo.FromPtr(request.Params.Force))
	if err != nil {
		return watchlistapi.GetWatchOrder502JSONResponse{BadGatewayJSONResponse: newBadGateway(apiErrorAniList, err.Error())}, nil
	}
	apiRec := apiWatchOrderView(rec)
	return watchlistapi.GetWatchOrder200JSONResponse(apiRec), nil
}

func (server *watchlistServer) GetWatchOrders(_ context.Context, _ watchlistapi.GetWatchOrdersRequestObject) (watchlistapi.GetWatchOrdersResponseObject, error) {
	orders, err := LoadWatchOrders(getBaseDir())
	if err != nil {
		return watchlistapi.GetWatchOrders500JSONResponse{ServerErrorJSONResponse: newServerError(apiErrorWatchOrdersReadFailed, err.Error())}, nil
	}
	records := make([]watchlistapi.WatchOrderRecord, 0, len(orders))
	media := LoadItemsMetadata()
	tracking := loadWatchOrderTracking(getBaseDir())
	for _, record := range orders {
		records = append(records, enrichWatchOrderViewWithTracking(
			apiWatchOrderRecordWithMedia(record, media), record, orders, media, tracking))
	}
	slices.SortFunc(records, func(a, b watchlistapi.WatchOrderRecord) int {
		return strings.Compare(a.Title, b.Title)
	})
	return watchlistapi.GetWatchOrders200JSONResponse(records), nil
}

func (server *watchlistServer) PatchWatchOrder(_ context.Context, request watchlistapi.PatchWatchOrderRequestObject) (watchlistapi.PatchWatchOrderResponseObject, error) {
	if request.Body == nil || strings.TrimSpace(request.Body.WatchlistId) == "" {
		return watchlistapi.PatchWatchOrder400JSONResponse{BadRequestJSONResponse: newBadRequest(apiErrorInvalidWatchOrderPatch, "watchlist_id is required")}, nil
	}
	input := request.Body
	baseDir := getBaseDir()
	// A lock or file failure is not a bad patch: retrying is what fixes it, and a
	// 400 would tell the client the edit itself was refused.
	unlock, err := lockWatchOrders(baseDir)
	if err != nil {
		return watchlistapi.PatchWatchOrder500JSONResponse{ServerErrorJSONResponse: newServerError(apiErrorWatchOrderSaveFailed, err.Error())}, nil
	}
	watchOrderFileMu.Lock()
	locked := true
	defer func() {
		if locked {
			watchOrderFileMu.Unlock()
			unlock()
		}
	}()

	orders, err := loadWatchOrdersLocked(baseDir)
	if err != nil {
		return watchlistapi.PatchWatchOrder500JSONResponse{ServerErrorJSONResponse: newServerError(apiErrorWatchOrderReadFailed, err.Error())}, nil
	}
	record, key, found := FindWatchOrderRecord(orders, input.WatchlistId, 0, "")
	if !found {
		return watchlistapi.PatchWatchOrder404JSONResponse{NotFoundJSONResponse: newNotFound(apiErrorWatchOrderNotFound, "watch order record was not found")}, nil
	}
	if err := applyWatchOrderPatch(&record, input); err != nil {
		if errors.Is(err, errWatchOrderEntryNotFound) {
			return watchlistapi.PatchWatchOrder404JSONResponse{NotFoundJSONResponse: newNotFound(apiErrorWatchOrderEntryNotFound, err.Error())}, nil
		}
		return watchlistapi.PatchWatchOrder400JSONResponse{BadRequestJSONResponse: newBadRequest(apiErrorInvalidWatchOrderPatch, err.Error())}, nil
	}
	orders[key] = record
	if err := saveWatchOrdersLocked(baseDir, orders); err != nil {
		return watchlistapi.PatchWatchOrder500JSONResponse{ServerErrorJSONResponse: newServerError(apiErrorWatchOrderSaveFailed, err.Error())}, nil
	}
	watchOrderFileMu.Unlock()
	unlock()
	locked = false
	if owner := strings.TrimSpace(record.WatchlistID); owner != "" {
		_ = repairWatchOrderItem(owner, record)
	}
	GlobalHub.Broadcast()
	return watchlistapi.PatchWatchOrder200JSONResponse(apiWatchOrderView(record)), nil
}

func validWatchOrderSection(value string) bool {
	switch WatchOrderSection(value) {
	case WatchOrderSectionMain, WatchOrderSectionSideStory, WatchOrderSectionAlternative,
		WatchOrderSectionSummary, WatchOrderSectionReading:
		return true
	}
	return false
}

func (server *watchlistServer) SetWatchOrderEntryWatched(_ context.Context, request watchlistapi.SetWatchOrderEntryWatchedRequestObject) (watchlistapi.SetWatchOrderEntryWatchedResponseObject, error) {
	watchlistID := cleanID(request.Id)
	if watchlistID == "" || request.EntryId <= 0 || request.Body == nil {
		return watchlistapi.SetWatchOrderEntryWatched400JSONResponse{BadRequestJSONResponse: newBadRequest(apiErrorInvalidWatchOrderMutation, "watchlist id, entry id, and watched are required")}, nil
	}
	baseDir := getBaseDir()
	unlock, locked := lockStorageFiles()
	if !locked {
		return watchlistapi.SetWatchOrderEntryWatched500JSONResponse{ServerErrorJSONResponse: newServerError(apiErrorWatchOrderSaveFailed, "could not lock watchlist storage")}, nil
	}
	defer func() {
		if locked {
			unlock()
		}
	}()
	if !prepareItemMutationLocked(watchlistID) {
		return watchlistapi.SetWatchOrderEntryWatched500JSONResponse{ServerErrorJSONResponse: newServerError(apiErrorWatchOrderSaveFailed, "could not recover pending edits")}, nil
	}
	// The root lock covers both baselines and the commit. Read items before
	// taking the watch order mutex because loading journal state reads orders.
	// PatchWatchOrder locks only the orders file, so the two handlers keep
	// same lock order (storage root, then watch-orders file) so linked progress
	// and row-local Seen marks cannot race with a patch or provider refresh.
	media, err := loadItemsLocked()
	if err != nil {
		return watchlistapi.SetWatchOrderEntryWatched500JSONResponse{ServerErrorJSONResponse: newServerError(apiErrorWatchOrderReadFailed, err.Error())}, nil
	}
	mediaByID := watchOrderItemsByID(media)
	orders, err := LoadWatchOrders(baseDir)
	if err != nil {
		return watchlistapi.SetWatchOrderEntryWatched500JSONResponse{ServerErrorJSONResponse: newServerError(apiErrorWatchOrderReadFailed, err.Error())}, nil
	}
	record, key, found := FindWatchOrderRecord(orders, watchlistID, 0, "")
	if !found {
		return watchlistapi.SetWatchOrderEntryWatched404JSONResponse{NotFoundJSONResponse: newNotFound(apiErrorWatchOrderNotFound, "watch order record was not found")}, nil
	}
	entryIndex, foundEntry := record.watchOrderEntryIndex(uint64(request.EntryId))
	if !foundEntry {
		return watchlistapi.SetWatchOrderEntryWatched404JSONResponse{NotFoundJSONResponse: newNotFound(apiErrorWatchOrderEntryNotFound, "watch order entry was not found")}, nil
	}
	entry := watchOrderEntryWithOverrides(record, record.Items[entryIndex])
	watched := request.Body.Watched
	linked, found := watchOrderEntryLink(record, entry, mediaByID, media)
	var linkedPtr *MediaItem
	if found {
		linkedPtr = &linked
	}

	storedEntry := record.Items[entryIndex]
	progressEdit := watchOrderEntryWatchedEdit(&record, entryIndex, entry, linkedPtr, watched)

	if progressEdit != nil {
		if err := markLinkedProgressLocked(watchlistID, record, storedEntry, linked, progressEdit); err != nil {
			return watchlistapi.SetWatchOrderEntryWatched500JSONResponse{ServerErrorJSONResponse: newServerError(apiErrorWatchProgressSaveFailed, err.Error())}, nil
		}
		record.Items[entryIndex].Seen = false
	} else {
		orders[key] = record
		unlockOrders, lockErr := lockWatchOrdersFile(baseDir)
		if lockErr != nil {
			return watchlistapi.SetWatchOrderEntryWatched500JSONResponse{ServerErrorJSONResponse: newServerError(apiErrorWatchOrderSaveFailed, lockErr.Error())}, nil
		}
		watchOrderFileMu.Lock()
		err := saveWatchOrdersLocked(baseDir, orders)
		watchOrderFileMu.Unlock()
		unlockOrders()
		if err != nil {
			return watchlistapi.SetWatchOrderEntryWatched500JSONResponse{ServerErrorJSONResponse: newServerError(apiErrorWatchOrderSaveFailed, err.Error())}, nil
		}
	}
	unlock()
	locked = false
	GlobalHub.Broadcast()
	// Only the record's own TV item owns its season count.
	if linkedPtr != nil && linked.IsTV() && strings.EqualFold(linked.ID, record.WatchlistID) {
		_ = repairWatchOrderItem(linked.ID, record)
	}
	return watchlistapi.SetWatchOrderEntryWatched200JSONResponse(apiWatchOrderView(record)), nil
}

// watchOrderEntryWatchedEdit stores a mark as either progress on the linked
// item or the row's own Seen flag. A linked row reports state from its
// progress, so Seen stays clear there; a stale true would hide the next
// episode's "Airing" hint.
func watchOrderEntryWatchedEdit(record *WatchOrderRecord, entryIndex int, entry WatchOrderStoredEntry,
	linked *MediaItem, watched bool) func(*MediaItem) (eventPayloadData, error) {
	if linked == nil {
		record.Items[entryIndex].Seen = watched
		return nil
	}
	if linked.IsMovie() {
		return progressMutation(SetProgressPayload{Completed: lo.ToPtr(watched)})
	}
	if isReadingType(linked.Type) {
		// A reading row means the whole work.
		payload := SetProgressPayload{Completed: lo.ToPtr(watched)}
		if !watched {
			payload.Progress = lo.ToPtr(uint32(0))
		}
		return progressMutation(payload)
	}
	if season, pinned := watchOrderSeasonOverride(*record, entry); pinned && season == 0 {
		record.Items[entryIndex].Seen = watched
		return nil
	}
	if season := BuildWatchOrderSeasons(*record).unitForEntry(entry); season > 0 &&
		watchOrderEntryAired(entry, time.Now().UTC().Format(time.DateOnly)) {
		return seasonProgressMutation(uint32(season), watched)
	}
	// An unaired row has no season progress; record the choice on the row.
	record.Items[entryIndex].Seen = watched
	return nil
}

func (server *watchlistServer) CheckAnimeWatchOrders(_ context.Context, request watchlistapi.CheckAnimeWatchOrdersRequestObject) (watchlistapi.CheckAnimeWatchOrdersResponseObject, error) {
	force := request.Body != nil && lo.FromPtr(request.Body.Force)
	ctx, cancel := server.jobContext(5 * time.Minute)
	defer cancel()
	count, failures := CheckAllAnimeWatchOrdersReport(ctx, getBaseDir(), force)
	response := watchlistapi.UpdatedCount{UpdatedCount: int64(count)}
	if len(failures) > 0 {
		response.FailedCount = lo.ToPtr(int64(len(failures)))
		response.Failures = &failures
	}
	return watchlistapi.CheckAnimeWatchOrders200JSONResponse(response), nil
}

func SaveWatchOrderRecord(baseDir string, record WatchOrderRecord) error {
	return SaveWatchOrderRecordReplacing(baseDir, "", record)
}

// SaveWatchOrderRecordReplacing writes `record` and removes the record stored
// under `previousKey` when the record now lives under another key (a title-only
// record repaired into the watchlist-id slot).
func SaveWatchOrderRecordReplacing(baseDir, previousKey string, record WatchOrderRecord) error {
	return SaveWatchOrderRecordMerging(baseDir, previousKey, record, nil)
}

// SaveWatchOrderRecordMerging reads, merges, and writes under one lock so stale
// network results cannot overwrite newer client edits. merge receives the
// current stored record while the lock is held.
func SaveWatchOrderRecordMerging(baseDir, previousKey string, record WatchOrderRecord,
	merge func(stored WatchOrderRecord, found bool) WatchOrderRecord) error {
	unlock, err := lockWatchOrders(baseDir)
	if err != nil {
		return err
	}
	defer unlock()
	watchOrderFileMu.Lock()
	defer watchOrderFileMu.Unlock()

	orders, err := loadWatchOrdersLocked(baseDir)
	if err != nil {
		return err
	}
	if merge != nil {
		stored, _, found := FindWatchOrderRecord(orders, record.WatchlistID,
			uint64(record.AniListID), record.Title)
		// Fallback lookup can find a sibling item's record; never transfer its
		// user-owned overrides or ordering to a different watchlist item.
		if found && !sameWatchOrderShow(stored, record) {
			stored, found = WatchOrderRecord{}, false
		}
		record = merge(stored, found)
	}
	k := recordKey(record)
	if previousKey != "" && !strings.EqualFold(previousKey, k) {
		if previous, exists := orders[previousKey]; exists && sameWatchOrderShow(previous, record) {
			delete(orders, previousKey)
		}
	}
	orders[k] = record
	return saveWatchOrdersLocked(baseDir, orders)
}
