// Item collection endpoints: list, create, patch, delete, restore and purge.

package watchlist

import (
	"context"
	"errors"
	"slices"
	"strings"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
	"github.com/samber/lo"
)

func (server *watchlistServer) GetItem(_ context.Context, request watchlistapi.GetItemRequestObject) (watchlistapi.GetItemResponseObject, error) {
	id, badReq := parseRequestID(request.Id)
	if badReq != nil {
		return watchlistapi.GetItem400JSONResponse{BadRequestJSONResponse: *badReq}, nil
	}
	item := GetItem(id)
	if item == nil {
		return watchlistapi.GetItem404JSONResponse{NotFoundJSONResponse: itemNotFound()}, nil
	}
	if IsIgnored(id) {
		item.IsIgnored = lo.ToPtr(true)
	}
	return watchlistapi.GetItem200JSONResponse(server.apiItemWithLocalPath(*item)), nil
}

func (server *watchlistServer) ListItems(ctx context.Context, request watchlistapi.ListItemsRequestObject) (watchlistapi.ListItemsResponseObject, error) {
	includeTrash := request.Params.IncludeTrash != nil && *request.Params.IncludeTrash
	var typeFilter MediaType
	if request.Params.Type != nil {
		typeFilter = MediaType(*request.Params.Type)
	}
	store := currentEventStore()
	if store == nil {
		return watchlistapi.ListItems500JSONResponse{ServerErrorJSONResponse: newServerError(apiErrorItemsUnavailable, "event store is not configured")}, nil
	}
	// Copy only the items this response returns instead of the whole state;
	// type filtering and the ignored flag happen inside the read view.
	var items []MediaItem
	var revision string
	err := store.ViewState(ctx, func(state WatchlistState, currentRevision string) {
		revision = currentRevision
		capacity := len(state.Items)
		if includeTrash {
			capacity += len(state.Trash)
		}
		items = make([]MediaItem, 0, capacity)
		add := func(item MediaItem) {
			if typeFilter != "" && item.Type != typeFilter {
				return
			}
			item.IsIgnored = nil
			if _, isIgnored := state.Ignored[item.ID]; isIgnored {
				item.IsIgnored = lo.ToPtr(true)
			}
			items = append(items, item)
		}
		for _, item := range state.Items {
			add(item)
		}
		if includeTrash {
			for _, item := range state.Trash {
				add(item)
			}
		}
	})
	if err != nil {
		return watchlistapi.ListItems500JSONResponse{ServerErrorJSONResponse: newServerError(apiErrorItemsUnavailable, err.Error())}, nil
	}
	slices.SortFunc(items, func(left, right MediaItem) int { return right.AddedAt.Compare(left.AddedAt) })
	enrichLocalPaths(items)
	remote := remoteAvailability(getBaseDir())
	for i := range items {
		items[i].RemoteHosts = remote.hosts[cleanID(items[i].ID)]
	}
	revision = decorateWatchlistRevision(getBaseDir(), revision)
	return watchlistapi.ListItems200JSONResponse{
		Body: server.apiItems(items),
		Headers: watchlistapi.ListItems200ResponseHeaders{
			XWatchlistRevision: &revision,
		},
	}, nil
}

// CreateItem adds a title and, for TV, kicks off the metadata pass that the
// response does not wait for.
func (server *watchlistServer) CreateItem(ctx context.Context, request watchlistapi.CreateItemRequestObject) (watchlistapi.CreateItemResponseObject, error) {
	if request.Body == nil {
		return watchlistapi.CreateItem400JSONResponse{BadRequestJSONResponse: newBadRequest(apiErrorInvalidItemPayload, msgRequestBodyRequired)}, nil
	}
	payload, err := createItemPayloadFromInput(*request.Body)
	if err != nil {
		return watchlistapi.CreateItem400JSONResponse{BadRequestJSONResponse: newBadRequest(apiErrorInvalidItemPayload, err.Error())}, nil
	}

	cid := cleanID(payload.ID)
	cleanTitle := strings.TrimSpace(payload.Title)
	if cid == "" {
		return watchlistapi.CreateItem400JSONResponse{BadRequestJSONResponse: newBadRequest(apiErrorInvalidMediaID, msgIDRequired)}, nil
	}
	if !mediaIDPattern.MatchString(cid) {
		return watchlistapi.CreateItem400JSONResponse{BadRequestJSONResponse: newBadRequest(apiErrorInvalidMediaID, "id contains unsupported characters")}, nil
	}
	if cleanTitle == "" {
		if existing := GetItem(cid); existing != nil {
			cleanTitle = existing.Title
		}
	}
	if cleanTitle == "" {
		return watchlistapi.CreateItem400JSONResponse{BadRequestJSONResponse: newBadRequest(apiErrorInvalidTitle, "title is required")}, nil
	}
	payload.ID = cid
	payload.Title = cleanTitle

	saved, implicitProgress := addOrUpdateItem(ctx, payload, false)
	if !saved {
		return watchlistapi.CreateItem500JSONResponse{ServerErrorJSONResponse: newServerError(apiErrorItemSaveFailed, "failed to save item")}, nil
	}
	// A Kindle import sends it with the create: a follow-up patch could reach the
	// daemon before the item exists and 404.
	if lastRead := strings.TrimSpace(lo.FromPtr(request.Body.LastRead)); lastRead != "" {
		if _, saveErr := withStorageLockErr(func() (struct{}, error) {
			return struct{}{}, patchLocalState(cid, PatchItemPayload{LastRead: &lastRead})
		}); saveErr != nil {
			return watchlistapi.CreateItem500JSONResponse{ServerErrorJSONResponse: newServerError(apiErrorItemSaveFailed, saveErr.Error())}, nil
		}
		broadcastWatchlistChange()
	}
	if payload.Type == MediaTypeTV || payload.Type == MediaTypeMovie {
		server.startRelatedTitleFetch(cid)
	}
	if payload.Type == MediaTypeTV {
		if startWatchlistBackgroundJob() {
			go func() {
				defer finishWatchlistBackgroundJob()
				refreshItemMetadataAfterCreate(server.daemonCtx, cid, server.repoPath, implicitProgress, server.itemRatings)
			}()
		}
	}
	scheduleCalendarSync(server.repoPath)
	return watchlistapi.CreateItem201Response{}, nil
}

func (server *watchlistServer) PatchItem(_ context.Context, request watchlistapi.PatchItemRequestObject) (watchlistapi.PatchItemResponseObject, error) {
	id, badReq := parseRequestID(request.Id)
	if badReq != nil {
		return watchlistapi.PatchItem400JSONResponse{BadRequestJSONResponse: *badReq}, nil
	}
	if request.Body == nil {
		return watchlistapi.PatchItem400JSONResponse{BadRequestJSONResponse: newBadRequest(apiErrorInvalidItemPatch, msgRequestBodyRequired)}, nil
	}
	input := request.Body
	patch := PatchItemPayload{
		Title:           input.Title,
		Creator:         input.Creator,
		Notes:           input.Notes,
		Tags:            input.Tags,
		Synopsis:        input.Synopsis,
		CoverURL:        input.CoverUrl,
		Status:          input.Status,
		UnitName:        input.UnitName,
		TrackNextSeason: input.TrackNextSeason,
		Collection:      input.Collection,
		LastRead:        input.LastRead,
		PosterStatus:    input.PosterStatus,
		KindleIgnored:   input.KindleIgnored,
	}
	if input.Type != nil {
		mediaType := MediaType(*input.Type)
		patch.Type = &mediaType
	}
	var err error
	if patch.Progress, err = contractUnitPtr(input.Progress, contractUnitFieldProgress); err != nil {
		return watchlistapi.PatchItem400JSONResponse{BadRequestJSONResponse: newBadRequest(apiErrorInvalidItemPatch, err.Error())}, nil
	}
	if patch.TotalUnits, err = contractUnitPtr(input.TotalUnits, contractUnitFieldTotalUnits); err != nil {
		return watchlistapi.PatchItem400JSONResponse{BadRequestJSONResponse: newBadRequest(apiErrorInvalidItemPatch, err.Error())}, nil
	}
	item, err := PatchItemWithOperationID(id, patch, input.OperationId)
	if err != nil {
		if errors.Is(err, errInvalidItemPatch) || errors.Is(err, errInvalidOperationID) {
			return watchlistapi.PatchItem400JSONResponse{BadRequestJSONResponse: newBadRequest(apiErrorInvalidItemPatch, err.Error())}, nil
		}
		if errors.Is(err, errOperationIDReused) {
			return watchlistapi.PatchItem409JSONResponse{ConflictJSONResponse: newConflict(apiErrorOperationIDReused, "operation_id was already used for a different item or patch")}, nil
		}
		return watchlistapi.PatchItem500JSONResponse{ServerErrorJSONResponse: itemSaveFailed(err)}, nil
	}
	if item == nil {
		return watchlistapi.PatchItem404JSONResponse{NotFoundJSONResponse: itemNotFound()}, nil
	}
	broadcastWatchlistChange()
	return watchlistapi.PatchItem200JSONResponse(server.apiItemWithLocalPath(*item)), nil
}

func (server *watchlistServer) DeleteItem(_ context.Context, request watchlistapi.DeleteItemRequestObject) (watchlistapi.DeleteItemResponseObject, error) {
	id, badReq := parseRequestID(request.Id)
	if badReq != nil {
		return watchlistapi.DeleteItem400JSONResponse{BadRequestJSONResponse: *badReq}, nil
	}
	deleted, ok := DeleteItemIfExists(id)
	if !ok {
		return watchlistapi.DeleteItem500JSONResponse{ServerErrorJSONResponse: newServerError(apiErrorItemDeleteFailed, "failed to delete item")}, nil
	}
	if !deleted {
		return watchlistapi.DeleteItem404JSONResponse{NotFoundJSONResponse: itemNotFound()}, nil
	}
	scheduleCalendarSync(server.repoPath)
	return watchlistapi.DeleteItem204Response{}, nil
}

func (server *watchlistServer) RestoreItem(_ context.Context, request watchlistapi.RestoreItemRequestObject) (watchlistapi.RestoreItemResponseObject, error) {
	id, badReq := parseRequestID(request.Id)
	if badReq != nil {
		return watchlistapi.RestoreItem400JSONResponse{BadRequestJSONResponse: *badReq}, nil
	}
	restored, err := RestoreItem(id)
	if err != nil {
		return watchlistapi.RestoreItem500JSONResponse{ServerErrorJSONResponse: newServerError(apiErrorItemRestoreFailed, err.Error())}, nil
	}
	if restored == nil {
		// Restore is idempotent when this node still has the active item, even if
		// another client retained a local-only deletion after a failed request.
		if active := GetItem(id); active != nil {
			if IsIgnored(id) {
				active.IsIgnored = lo.ToPtr(true)
			}
			return watchlistapi.RestoreItem200JSONResponse(server.apiItemWithLocalPath(*active)), nil
		}
		return watchlistapi.RestoreItem404JSONResponse{NotFoundJSONResponse: newNotFound(apiErrorItemNotFound, "item was not found in trash")}, nil
	}
	scheduleCalendarSync(server.repoPath)
	if IsIgnored(id) {
		restored.IsIgnored = lo.ToPtr(true)
	}
	return watchlistapi.RestoreItem200JSONResponse(server.apiItemWithLocalPath(*restored)), nil
}
