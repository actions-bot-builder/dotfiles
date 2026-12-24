// Item collection endpoints: list, create, patch, delete, restore and purge.

package app

import (
	"context"
	"errors"
	"slices"
	"strings"

	catalogue "github.com/actions-bot-builder/dotfiles/watchlistd/catalogue"
	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	lan "github.com/actions-bot-builder/dotfiles/watchlistd/media/lan"
	storage "github.com/actions-bot-builder/dotfiles/watchlistd/storage"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
	"github.com/samber/lo"
)

func (server *WatchlistServer) GetItem(_ context.Context, request watchlistapi.GetItemRequestObject) (watchlistapi.GetItemResponseObject, error) {
	id, badReq := parseRequestID(request.Id)
	if badReq != nil {
		return watchlistapi.GetItem400JSONResponse{BadRequestJSONResponse: *badReq}, nil
	}
	item := storage.GetItem(id)
	if item == nil {
		return watchlistapi.GetItem404JSONResponse{NotFoundJSONResponse: core.ItemNotFound()}, nil
	}
	if storage.IsIgnored(id) {
		item.IsIgnored = lo.ToPtr(true)
	}
	return watchlistapi.GetItem200JSONResponse(server.apiItemWithLocalPath(*item)), nil
}

func (server *WatchlistServer) ListItems(ctx context.Context, request watchlistapi.ListItemsRequestObject) (watchlistapi.ListItemsResponseObject, error) {
	includeTrash := request.Params.IncludeTrash != nil && *request.Params.IncludeTrash
	var typeFilter core.MediaType
	if request.Params.Type != nil {
		typeFilter = core.MediaType(*request.Params.Type)
	}
	store := core.CurrentEventStore()
	if store == nil {
		return watchlistapi.ListItems500JSONResponse{ServerErrorJSONResponse: core.NewServerError(core.ApiErrorItemsUnavailable, "event store is not configured")}, nil
	}
	// Copy only the items this response returns instead of the whole state;
	// type filtering and the ignored flag happen inside the read view.
	var items []core.MediaItem
	var revision string
	err := store.ViewState(ctx, func(state core.WatchlistState, currentRevision string) {
		revision = currentRevision
		capacity := len(state.Items)
		if includeTrash {
			capacity += len(state.Trash)
		}
		items = make([]core.MediaItem, 0, capacity)
		add := func(item core.MediaItem) {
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
		return watchlistapi.ListItems500JSONResponse{ServerErrorJSONResponse: core.NewServerError(core.ApiErrorItemsUnavailable, err.Error())}, nil
	}
	slices.SortFunc(items, func(left, right core.MediaItem) int { return right.AddedAt.Compare(left.AddedAt) })
	lan.EnrichLocalPaths(items)
	remote := lan.RemoteAvailability(core.GetBaseDir())
	for i := range items {
		items[i].RemoteHosts = remote.Hosts[core.CleanID(items[i].ID)]
	}
	revision = DecorateWatchlistRevision(core.GetBaseDir(), revision)
	return watchlistapi.ListItems200JSONResponse{
		Body: server.ApiItems(items),
		Headers: watchlistapi.ListItems200ResponseHeaders{
			XWatchlistRevision: &revision,
		},
	}, nil
}

// CreateItem adds a title and, for TV, kicks off the metadata pass that the
// response does not wait for.
func (server *WatchlistServer) CreateItem(ctx context.Context, request watchlistapi.CreateItemRequestObject) (watchlistapi.CreateItemResponseObject, error) {
	if request.Body == nil {
		return watchlistapi.CreateItem400JSONResponse{BadRequestJSONResponse: core.NewBadRequest(core.ApiErrorInvalidItemPayload, core.MsgRequestBodyRequired)}, nil
	}
	payload, err := CreateItemPayloadFromInput(*request.Body)
	if err != nil {
		return watchlistapi.CreateItem400JSONResponse{BadRequestJSONResponse: core.NewBadRequest(core.ApiErrorInvalidItemPayload, err.Error())}, nil
	}

	cid := core.CleanID(payload.ID)
	cleanTitle := strings.TrimSpace(payload.Title)
	if cid == "" {
		return watchlistapi.CreateItem400JSONResponse{BadRequestJSONResponse: core.NewBadRequest(core.ApiErrorInvalidMediaID, core.MsgIDRequired)}, nil
	}
	if !core.MediaIDPattern.MatchString(cid) {
		return watchlistapi.CreateItem400JSONResponse{BadRequestJSONResponse: core.NewBadRequest(core.ApiErrorInvalidMediaID, "id contains unsupported characters")}, nil
	}
	if cleanTitle == "" {
		if existing := storage.GetItem(cid); existing != nil {
			cleanTitle = existing.Title
		}
	}
	if cleanTitle == "" {
		return watchlistapi.CreateItem400JSONResponse{BadRequestJSONResponse: core.NewBadRequest(core.ApiErrorInvalidTitle, "title is required")}, nil
	}
	payload.ID = cid
	payload.Title = cleanTitle

	saved, implicitProgress := storage.AddOrUpdateItemWithRefresh(ctx, payload, false)
	if !saved {
		return watchlistapi.CreateItem500JSONResponse{ServerErrorJSONResponse: core.NewServerError(core.ApiErrorItemSaveFailed, "failed to save item")}, nil
	}
	// A Kindle import sends it with the create: a follow-up patch could reach the
	// daemon before the item exists and 404.
	if lastRead := strings.TrimSpace(lo.FromPtr(request.Body.LastRead)); lastRead != "" {
		if _, saveErr := core.WithStorageLockErr(func() (struct{}, error) {
			return struct{}{}, storage.PatchLocalState(cid, core.PatchItemPayload{LastRead: &lastRead})
		}); saveErr != nil {
			return watchlistapi.CreateItem500JSONResponse{ServerErrorJSONResponse: core.NewServerError(core.ApiErrorItemSaveFailed, saveErr.Error())}, nil
		}
		broadcastWatchlistChange()
	}
	if payload.Type == core.MediaTypeTV || payload.Type == core.MediaTypeMovie {
		server.startRelatedTitleFetch(cid)
	}
	if payload.Type == core.MediaTypeTV {
		if core.StartWatchlistBackgroundJob() {
			go func() {
				defer core.FinishWatchlistBackgroundJob()
				RefreshItemMetadataAfterCreate(server.DaemonCtx, cid, server.RepoPath, implicitProgress, server.ItemRatings)
			}()
		}
	}
	catalogue.ScheduleCalendarSyncAfterMutation(server.RepoPath)
	return watchlistapi.CreateItem201Response{}, nil
}

func (server *WatchlistServer) PatchItem(_ context.Context, request watchlistapi.PatchItemRequestObject) (watchlistapi.PatchItemResponseObject, error) {
	id, badReq := parseRequestID(request.Id)
	if badReq != nil {
		return watchlistapi.PatchItem400JSONResponse{BadRequestJSONResponse: *badReq}, nil
	}
	if request.Body == nil {
		return watchlistapi.PatchItem400JSONResponse{BadRequestJSONResponse: core.NewBadRequest(core.ApiErrorInvalidItemPatch, core.MsgRequestBodyRequired)}, nil
	}
	input := request.Body
	patch := core.PatchItemPayload{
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
		mediaType := core.MediaType(*input.Type)
		patch.Type = &mediaType
	}
	var err error
	if patch.Progress, err = ContractUnitPtr(input.Progress, ContractUnitFieldProgress); err != nil {
		return watchlistapi.PatchItem400JSONResponse{BadRequestJSONResponse: core.NewBadRequest(core.ApiErrorInvalidItemPatch, err.Error())}, nil
	}
	if patch.TotalUnits, err = ContractUnitPtr(input.TotalUnits, ContractUnitFieldTotalUnits); err != nil {
		return watchlistapi.PatchItem400JSONResponse{BadRequestJSONResponse: core.NewBadRequest(core.ApiErrorInvalidItemPatch, err.Error())}, nil
	}
	item, err := storage.PatchItemWithOperationID(id, patch, input.OperationId)
	if err != nil {
		if errors.Is(err, storage.ErrInvalidItemPatch) || errors.Is(err, storage.ErrInvalidOperationID) {
			return watchlistapi.PatchItem400JSONResponse{BadRequestJSONResponse: core.NewBadRequest(core.ApiErrorInvalidItemPatch, err.Error())}, nil
		}
		if errors.Is(err, core.ErrOperationIDReused) {
			return watchlistapi.PatchItem409JSONResponse{ConflictJSONResponse: core.NewConflict(core.ApiErrorOperationIDReused, "operation_id was already used for a different item or patch")}, nil
		}
		return watchlistapi.PatchItem500JSONResponse{ServerErrorJSONResponse: core.ItemSaveFailed(err)}, nil
	}
	if item == nil {
		return watchlistapi.PatchItem404JSONResponse{NotFoundJSONResponse: core.ItemNotFound()}, nil
	}
	broadcastWatchlistChange()
	return watchlistapi.PatchItem200JSONResponse(server.apiItemWithLocalPath(*item)), nil
}

func (server *WatchlistServer) DeleteItem(_ context.Context, request watchlistapi.DeleteItemRequestObject) (watchlistapi.DeleteItemResponseObject, error) {
	id, badReq := parseRequestID(request.Id)
	if badReq != nil {
		return watchlistapi.DeleteItem400JSONResponse{BadRequestJSONResponse: *badReq}, nil
	}
	deleted, ok := storage.DeleteItemIfExists(id)
	if !ok {
		return watchlistapi.DeleteItem500JSONResponse{ServerErrorJSONResponse: core.NewServerError(core.ApiErrorItemDeleteFailed, "failed to delete item")}, nil
	}
	if !deleted {
		return watchlistapi.DeleteItem404JSONResponse{NotFoundJSONResponse: core.ItemNotFound()}, nil
	}
	catalogue.ScheduleCalendarSyncAfterMutation(server.RepoPath)
	return watchlistapi.DeleteItem204Response{}, nil
}

func (server *WatchlistServer) RestoreItem(_ context.Context, request watchlistapi.RestoreItemRequestObject) (watchlistapi.RestoreItemResponseObject, error) {
	id, badReq := parseRequestID(request.Id)
	if badReq != nil {
		return watchlistapi.RestoreItem400JSONResponse{BadRequestJSONResponse: *badReq}, nil
	}
	restored, err := storage.RestoreItem(id)
	if err != nil {
		return watchlistapi.RestoreItem500JSONResponse{ServerErrorJSONResponse: core.NewServerError(core.ApiErrorItemRestoreFailed, err.Error())}, nil
	}
	if restored == nil {
		// Restore is idempotent when this node still has the active item, even if
		// another client retained a local-only deletion after a failed request.
		if active := storage.GetItem(id); active != nil {
			if storage.IsIgnored(id) {
				active.IsIgnored = lo.ToPtr(true)
			}
			return watchlistapi.RestoreItem200JSONResponse(server.apiItemWithLocalPath(*active)), nil
		}
		return watchlistapi.RestoreItem404JSONResponse{NotFoundJSONResponse: core.NewNotFound(core.ApiErrorItemNotFound, "item was not found in trash")}, nil
	}
	catalogue.ScheduleCalendarSyncAfterMutation(server.RepoPath)
	if storage.IsIgnored(id) {
		restored.IsIgnored = lo.ToPtr(true)
	}
	return watchlistapi.RestoreItem200JSONResponse(server.apiItemWithLocalPath(*restored)), nil
}
