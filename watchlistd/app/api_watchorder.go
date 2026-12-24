// Watch-order endpoints: fetch, patch, entry progress and anime checks.

package app

import (
	"context"
	"errors"
	"fmt"
	"log/slog"
	"slices"
	"strings"
	"time"

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	storage "github.com/actions-bot-builder/dotfiles/watchlistd/storage"
	watchorder "github.com/actions-bot-builder/dotfiles/watchlistd/watchorder"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
	"github.com/samber/lo"
)

func (server *WatchlistServer) FetchOrGetWatchOrder(ctx context.Context, title string, watchlistID string, force bool) (watchorder.WatchOrderRecord, error) {
	searchTitle := title
	if searchTitle == "" && watchlistID != "" {
		if item := storage.GetItem(watchlistID); item != nil {
			searchTitle = item.Title
		}
	}
	if searchTitle == "" {
		return watchorder.WatchOrderRecord{}, errors.New("title or watchlist id is required")
	}

	rec, recKey, storedUsable, err := loadWatchOrderRecordFor(watchlistID, searchTitle)
	if err != nil {
		return watchorder.WatchOrderRecord{}, err
	}

	if storedWatchOrderAnswers(rec, storedUsable, force) {
		return repairWatchOrderItem(watchlistID, rec), nil
	}

	// Keep a separate daily stamp: unmatched titles have no record to hold it,
	// and forced or concurrent opens must not repeat the rate-limited graph walk.
	lookupKey := watchorder.WatchOrderLookupKey(watchlistID, searchTitle)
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
	if last, seen := core.GetAnimeWatchOrderChecked(lookupKey); seen &&
		time.Since(last) < watchorder.AnimeWatchOrderLookupInterval {
		if len(rec.Items) > 0 {
			rec = repairWatchOrderItem(watchlistID, rec)
			return rec, nil
		}
		return watchorder.WatchOrderRecord{}, fmt.Errorf(
			"%w: title %q (checked less than 24 hours ago)", core.ErrAniListTitleMissing, searchTitle)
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
		if errors.Is(err, core.ErrAniListTitleMissing) {
			core.RecordAnimeWatchOrderChecked(lookupKey, time.Now().UTC())
		}
		// AniList rate limits hard. A forced refresh must not turn a usable
		// stored record into an error for the caller.
		if len(rec.Items) > 0 {
			rec = repairWatchOrderItem(watchlistID, rec)
			return rec, nil
		}
		return watchorder.WatchOrderRecord{}, err
	}

	markedAt := time.Time{}
	if item := storage.GetItem(watchlistID); item != nil {
		markedAt = watchorder.LastWatchedMarkedAt(item)
	}
	merged, _ := watchorder.MergeWatchOrderTimeline(*timeline, rec, markedAt)
	merged.Title = graphTitle
	merged.WatchlistID = watchlistID
	now := time.Now().UTC()
	merged.LastCheckedAt = &now
	core.RecordAnimeWatchOrderChecked(lookupKey, now)

	// The AniList request can outlast a client edit; merge again under the save
	// lock so the fetched timeline cannot overwrite newer user state.
	terr := SaveWatchOrderRecordMerging(core.GetBaseDir(), recKey, merged,
		func(stored watchorder.WatchOrderRecord, found bool) watchorder.WatchOrderRecord {
			if !found {
				return merged
			}
			base, unrelated := watchorder.WatchOrderRecordForTitle(stored, graphTitle)
			if unrelated {
				return merged
			}
			fresh, _ := watchorder.MergeWatchOrderTimeline(*timeline, base, markedAt)
			fresh.Title = graphTitle
			fresh.WatchlistID = watchlistID
			// Only a record whose data changed gets a new last_checked_at, so a
			// refresh that found nothing new leaves the shared file byte-identical.
			if watchorder.WatchOrderContentEqual(base, fresh) {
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
func storedWatchOrderAnswers(rec watchorder.WatchOrderRecord, storedUsable, force bool) bool {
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
func repairWatchOrderItem(watchlistID string, record watchorder.WatchOrderRecord) watchorder.WatchOrderRecord {
	if strings.TrimSpace(watchlistID) == "" || len(record.Items) == 0 {
		return record
	}
	item := storage.GetItem(watchlistID)
	if item == nil {
		return record
	}
	markedAt := watchorder.LastWatchedMarkedAt(item)
	if watchorder.SanitizeWatchOrderNewFlags(&record, markedAt) {
		// Re-sanitize the record as it is now under the save lock: writing the
		// copy read for this request would undo a save that landed meanwhile.
		_ = SaveWatchOrderRecordMerging(core.GetBaseDir(), "", record,
			func(stored watchorder.WatchOrderRecord, found bool) watchorder.WatchOrderRecord {
				if !found {
					return record
				}
				base, unrelated := watchorder.WatchOrderRecordForTitle(stored, record.Title)
				if unrelated {
					return record
				}
				watchorder.SanitizeWatchOrderNewFlags(&base, markedAt)
				return base
			})
	}
	before := core.CloneMediaItem(*item)
	if watchorder.RepairWatchOrderItemState(item, record) {
		if err := watchorder.PersistWatchOrderItemState(before, *item); err != nil {
			slog.Warn("Watchlist: could not persist watch order repair",
				"id", watchlistID, "error", err)
		}
	}
	return record
}

// loadWatchOrderRecordFor reads the stored record for a title and blanks it when
// it belongs to another show, so callers can never serve or merge it. The
// boolean reports whether the record may be trusted as this title's own.
func loadWatchOrderRecordFor(watchlistID, title string) (watchorder.WatchOrderRecord, string, bool, error) {
	orders, err := watchorder.LoadWatchOrders(core.GetBaseDir())
	if err != nil {
		return watchorder.WatchOrderRecord{}, "", false, err
	}
	rec, recKey, found := watchorder.FindWatchOrderRecord(orders, watchlistID, 0, title)
	cleaned, unrelated := watchorder.WatchOrderRecordForTitle(rec, title)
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
	core.WatchlistMutex
	locks map[string]*watchOrderLookupLock
}{locks: make(map[string]*watchOrderLookupLock)}

type watchOrderLookupLock struct {
	mu   core.WatchlistMutex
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

func (server *WatchlistServer) GetWatchOrder(_ context.Context, request watchlistapi.GetWatchOrderRequestObject) (watchlistapi.GetWatchOrderResponseObject, error) {
	ctx, cancel := server.jobContext(5 * time.Minute)
	defer cancel()
	rec, err := server.FetchOrGetWatchOrder(ctx, lo.FromPtr(request.Params.Title), lo.FromPtr(request.Params.Id), lo.FromPtr(request.Params.Force))
	if err != nil {
		return watchlistapi.GetWatchOrder502JSONResponse{BadGatewayJSONResponse: core.NewBadGateway(core.ApiErrorAniList, err.Error())}, nil
	}
	apiRec := watchorder.ApiWatchOrderView(rec)
	return watchlistapi.GetWatchOrder200JSONResponse(apiRec), nil
}

func (server *WatchlistServer) GetWatchOrders(_ context.Context, _ watchlistapi.GetWatchOrdersRequestObject) (watchlistapi.GetWatchOrdersResponseObject, error) {
	orders, err := watchorder.LoadWatchOrders(core.GetBaseDir())
	if err != nil {
		return watchlistapi.GetWatchOrders500JSONResponse{ServerErrorJSONResponse: core.NewServerError(core.ApiErrorWatchOrdersReadFailed, err.Error())}, nil
	}
	records := make([]watchlistapi.WatchOrderRecord, 0, len(orders))
	media := storage.LoadItemsMetadata()
	tracking := watchorder.LoadWatchOrderTracking(core.GetBaseDir())
	for _, record := range orders {
		records = append(records, watchorder.EnrichWatchOrderViewWithTracking(
			watchorder.ApiWatchOrderRecordWithMedia(record, media), record, orders, media, tracking))
	}
	slices.SortFunc(records, func(a, b watchlistapi.WatchOrderRecord) int {
		return strings.Compare(a.Title, b.Title)
	})
	return watchlistapi.GetWatchOrders200JSONResponse(records), nil
}

func (server *WatchlistServer) PatchWatchOrder(_ context.Context, request watchlistapi.PatchWatchOrderRequestObject) (watchlistapi.PatchWatchOrderResponseObject, error) {
	if request.Body == nil || strings.TrimSpace(request.Body.WatchlistId) == "" {
		return watchlistapi.PatchWatchOrder400JSONResponse{BadRequestJSONResponse: core.NewBadRequest(core.ApiErrorInvalidWatchOrderPatch, "watchlist_id is required")}, nil
	}
	input := request.Body
	baseDir := core.GetBaseDir()
	// A lock or file failure is not a bad patch: retrying is what fixes it, and a
	// 400 would tell the client the edit itself was refused.
	unlock, err := watchorder.LockWatchOrders(baseDir)
	if err != nil {
		return watchlistapi.PatchWatchOrder500JSONResponse{ServerErrorJSONResponse: core.NewServerError(core.ApiErrorWatchOrderSaveFailed, err.Error())}, nil
	}
	watchorder.WatchOrderFileMu.Lock()
	locked := true
	defer func() {
		if locked {
			watchorder.WatchOrderFileMu.Unlock()
			unlock()
		}
	}()

	orders, err := watchorder.LoadWatchOrdersLocked(baseDir)
	if err != nil {
		return watchlistapi.PatchWatchOrder500JSONResponse{ServerErrorJSONResponse: core.NewServerError(core.ApiErrorWatchOrderReadFailed, err.Error())}, nil
	}
	record, key, found := watchorder.FindWatchOrderRecord(orders, input.WatchlistId, 0, "")
	if !found {
		return watchlistapi.PatchWatchOrder404JSONResponse{NotFoundJSONResponse: core.NewNotFound(core.ApiErrorWatchOrderNotFound, "watch order record was not found")}, nil
	}
	if err := watchorder.ApplyWatchOrderPatch(&record, input); err != nil {
		if errors.Is(err, watchorder.ErrWatchOrderEntryNotFound) {
			return watchlistapi.PatchWatchOrder404JSONResponse{NotFoundJSONResponse: core.NewNotFound(core.ApiErrorWatchOrderEntryNotFound, err.Error())}, nil
		}
		return watchlistapi.PatchWatchOrder400JSONResponse{BadRequestJSONResponse: core.NewBadRequest(core.ApiErrorInvalidWatchOrderPatch, err.Error())}, nil
	}
	orders[key] = record
	if err := watchorder.SaveWatchOrdersLocked(baseDir, orders); err != nil {
		return watchlistapi.PatchWatchOrder500JSONResponse{ServerErrorJSONResponse: core.NewServerError(core.ApiErrorWatchOrderSaveFailed, err.Error())}, nil
	}
	watchorder.WatchOrderFileMu.Unlock()
	unlock()
	locked = false
	if owner := strings.TrimSpace(record.WatchlistID); owner != "" {
		_ = repairWatchOrderItem(owner, record)
	}
	core.GlobalHub.Broadcast()
	return watchlistapi.PatchWatchOrder200JSONResponse(watchorder.ApiWatchOrderView(record)), nil
}

func (server *WatchlistServer) SetWatchOrderEntryWatched(_ context.Context, request watchlistapi.SetWatchOrderEntryWatchedRequestObject) (watchlistapi.SetWatchOrderEntryWatchedResponseObject, error) {
	watchlistID := core.CleanID(request.Id)
	if watchlistID == "" || request.EntryId <= 0 || request.Body == nil {
		return watchlistapi.SetWatchOrderEntryWatched400JSONResponse{BadRequestJSONResponse: core.NewBadRequest(core.ApiErrorInvalidWatchOrderMutation, "watchlist id, entry id, and watched are required")}, nil
	}
	baseDir := core.GetBaseDir()
	unlock, locked := core.LockStorageFiles()
	if !locked {
		return watchlistapi.SetWatchOrderEntryWatched500JSONResponse{ServerErrorJSONResponse: core.NewServerError(core.ApiErrorWatchOrderSaveFailed, "could not lock watchlist storage")}, nil
	}
	defer func() {
		if locked {
			unlock()
		}
	}()
	if !storage.PrepareItemMutationLocked(watchlistID) {
		return watchlistapi.SetWatchOrderEntryWatched500JSONResponse{ServerErrorJSONResponse: core.NewServerError(core.ApiErrorWatchOrderSaveFailed, "could not recover pending edits")}, nil
	}
	// The root lock covers both baselines and the commit. Read items before
	// taking the watch order mutex because loading journal state reads orders.
	// PatchWatchOrder locks only the orders file, so the two handlers keep
	// same lock order (storage root, then watch-orders file) so linked progress
	// and row-local Seen marks cannot race with a patch or provider refresh.
	media, err := storage.LoadItemsLocked()
	if err != nil {
		return watchlistapi.SetWatchOrderEntryWatched500JSONResponse{ServerErrorJSONResponse: core.NewServerError(core.ApiErrorWatchOrderReadFailed, err.Error())}, nil
	}
	mediaByID := watchorder.WatchOrderItemsByID(media)
	orders, err := watchorder.LoadWatchOrders(baseDir)
	if err != nil {
		return watchlistapi.SetWatchOrderEntryWatched500JSONResponse{ServerErrorJSONResponse: core.NewServerError(core.ApiErrorWatchOrderReadFailed, err.Error())}, nil
	}
	record, key, found := watchorder.FindWatchOrderRecord(orders, watchlistID, 0, "")
	if !found {
		return watchlistapi.SetWatchOrderEntryWatched404JSONResponse{NotFoundJSONResponse: core.NewNotFound(core.ApiErrorWatchOrderNotFound, "watch order record was not found")}, nil
	}
	entryIndex, foundEntry := record.WatchOrderEntryIndex(uint64(request.EntryId))
	if !foundEntry {
		return watchlistapi.SetWatchOrderEntryWatched404JSONResponse{NotFoundJSONResponse: core.NewNotFound(core.ApiErrorWatchOrderEntryNotFound, "watch order entry was not found")}, nil
	}
	entry := watchorder.WatchOrderEntryWithOverrides(record, record.Items[entryIndex])
	watched := request.Body.Watched
	linked, found := watchorder.WatchOrderEntryLink(record, entry, mediaByID, media)
	var linkedPtr *core.MediaItem
	if found {
		linkedPtr = &linked
	}

	storedEntry := record.Items[entryIndex]
	progressEdit := watchOrderEntryWatchedEdit(&record, entryIndex, entry, linkedPtr, watched)

	if progressEdit != nil {
		if err := watchorder.MarkLinkedProgressLocked(watchlistID, record, storedEntry, linked, progressEdit); err != nil {
			return watchlistapi.SetWatchOrderEntryWatched500JSONResponse{ServerErrorJSONResponse: core.NewServerError(core.ApiErrorWatchProgressSaveFailed, err.Error())}, nil
		}
		record.Items[entryIndex].Seen = false
	} else {
		orders[key] = record
		unlockOrders, lockErr := watchorder.LockWatchOrdersFile(baseDir)
		if lockErr != nil {
			return watchlistapi.SetWatchOrderEntryWatched500JSONResponse{ServerErrorJSONResponse: core.NewServerError(core.ApiErrorWatchOrderSaveFailed, lockErr.Error())}, nil
		}
		watchorder.WatchOrderFileMu.Lock()
		err := watchorder.SaveWatchOrdersLocked(baseDir, orders)
		watchorder.WatchOrderFileMu.Unlock()
		unlockOrders()
		if err != nil {
			return watchlistapi.SetWatchOrderEntryWatched500JSONResponse{ServerErrorJSONResponse: core.NewServerError(core.ApiErrorWatchOrderSaveFailed, err.Error())}, nil
		}
	}
	unlock()
	locked = false
	core.GlobalHub.Broadcast()
	// Only the record's own TV item owns its season count.
	if linkedPtr != nil && linked.IsTV() && strings.EqualFold(linked.ID, record.WatchlistID) {
		_ = repairWatchOrderItem(linked.ID, record)
	}
	return watchlistapi.SetWatchOrderEntryWatched200JSONResponse(watchorder.ApiWatchOrderView(record)), nil
}

// watchOrderEntryWatchedEdit stores a mark as either progress on the linked
// item or the row's own Seen flag. A linked row reports state from its
// progress, so Seen stays clear there; a stale true would hide the next
// episode's "Airing" hint.
func watchOrderEntryWatchedEdit(record *watchorder.WatchOrderRecord, entryIndex int, entry watchorder.WatchOrderStoredEntry,
	linked *core.MediaItem, watched bool) func(*core.MediaItem) (core.EventPayloadData, error) {
	if linked == nil {
		record.Items[entryIndex].Seen = watched
		return nil
	}
	if linked.IsMovie() {
		return storage.ProgressMutation(core.SetProgressPayload{Completed: lo.ToPtr(watched)})
	}
	if core.IsReadingType(linked.Type) {
		// A reading row means the whole work.
		payload := core.SetProgressPayload{Completed: lo.ToPtr(watched)}
		if !watched {
			payload.Progress = lo.ToPtr(uint32(0))
		}
		return storage.ProgressMutation(payload)
	}
	if season, pinned := watchorder.WatchOrderSeasonOverride(*record, entry); pinned && season == 0 {
		record.Items[entryIndex].Seen = watched
		return nil
	}
	if season := watchorder.BuildWatchOrderSeasons(*record).UnitForEntry(entry); season > 0 &&
		watchorder.WatchOrderEntryAired(entry, time.Now().UTC().Format(time.DateOnly)) {
		return storage.SeasonProgressMutation(uint32(season), watched)
	}
	// An unaired row has no season progress; record the choice on the row.
	record.Items[entryIndex].Seen = watched
	return nil
}

func (server *WatchlistServer) CheckAnimeWatchOrders(_ context.Context, request watchlistapi.CheckAnimeWatchOrdersRequestObject) (watchlistapi.CheckAnimeWatchOrdersResponseObject, error) {
	force := request.Body != nil && lo.FromPtr(request.Body.Force)
	ctx, cancel := server.jobContext(5 * time.Minute)
	defer cancel()
	count, failures := watchorder.CheckAllAnimeWatchOrdersReport(ctx, core.GetBaseDir(), force)
	response := watchlistapi.UpdatedCount{UpdatedCount: int64(count)}
	if len(failures) > 0 {
		response.FailedCount = lo.ToPtr(int64(len(failures)))
		response.Failures = &failures
	}
	return watchlistapi.CheckAnimeWatchOrders200JSONResponse(response), nil
}

func SaveWatchOrderRecord(baseDir string, record watchorder.WatchOrderRecord) error {
	return SaveWatchOrderRecordReplacing(baseDir, "", record)
}

// SaveWatchOrderRecordReplacing writes `record` and removes the record stored
// under `previousKey` when the record now lives under another key (a title-only
// record repaired into the watchlist-id slot).
func SaveWatchOrderRecordReplacing(baseDir, previousKey string, record watchorder.WatchOrderRecord) error {
	return SaveWatchOrderRecordMerging(baseDir, previousKey, record, nil)
}

// SaveWatchOrderRecordMerging reads, merges, and writes under one lock so stale
// network results cannot overwrite newer client edits. merge receives the
// current stored record while the lock is held.
func SaveWatchOrderRecordMerging(baseDir, previousKey string, record watchorder.WatchOrderRecord,
	merge func(stored watchorder.WatchOrderRecord, found bool) watchorder.WatchOrderRecord) error {
	unlock, err := watchorder.LockWatchOrders(baseDir)
	if err != nil {
		return err
	}
	defer unlock()
	watchorder.WatchOrderFileMu.Lock()
	defer watchorder.WatchOrderFileMu.Unlock()

	orders, err := watchorder.LoadWatchOrdersLocked(baseDir)
	if err != nil {
		return err
	}
	if merge != nil {
		stored, _, found := watchorder.FindWatchOrderRecord(orders, record.WatchlistID,
			uint64(record.AniListID), record.Title)
		// Fallback lookup can find a sibling item's record; never transfer its
		// user-owned overrides or ordering to a different watchlist item.
		if found && !watchorder.SameWatchOrderShow(stored, record) {
			stored, found = watchorder.WatchOrderRecord{}, false
		}
		record = merge(stored, found)
	}
	k := watchorder.RecordKey(record)
	if previousKey != "" && !strings.EqualFold(previousKey, k) {
		if previous, exists := orders[previousKey]; exists && watchorder.SameWatchOrderShow(previous, record) {
			delete(orders, previousKey)
		}
	}
	orders[k] = record
	return watchorder.SaveWatchOrdersLocked(baseDir, orders)
}
