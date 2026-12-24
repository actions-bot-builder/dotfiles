// Ignore-list and trash endpoints.

package app

import (
	"context"

	catalogue "github.com/actions-bot-builder/dotfiles/watchlistd/catalogue"
	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	storage "github.com/actions-bot-builder/dotfiles/watchlistd/storage"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
)

func (server *WatchlistServer) GetIgnoredList(_ context.Context, _ watchlistapi.GetIgnoredListRequestObject) (watchlistapi.GetIgnoredListResponseObject, error) {
	return watchlistapi.GetIgnoredList200JSONResponse(storage.LoadIgnored()), nil
}

func (server *WatchlistServer) AddIgnored(_ context.Context, request watchlistapi.AddIgnoredRequestObject) (watchlistapi.AddIgnoredResponseObject, error) {
	id, badReq := parseRequestID(request.Id)
	if badReq != nil {
		return watchlistapi.AddIgnored400JSONResponse{BadRequestJSONResponse: *badReq}, nil
	}
	if !storage.AddIgnored(id) {
		return watchlistapi.AddIgnored500JSONResponse{ServerErrorJSONResponse: core.NewServerError(core.ApiErrorIgnoredUpdateFailed, "failed to update ignored list")}, nil
	}
	catalogue.ScheduleCalendarSyncAfterMutation(server.RepoPath)
	return watchlistapi.AddIgnored200Response{}, nil
}

func (server *WatchlistServer) RemoveIgnored(_ context.Context, request watchlistapi.RemoveIgnoredRequestObject) (watchlistapi.RemoveIgnoredResponseObject, error) {
	id, badReq := parseRequestID(request.Id)
	if badReq != nil {
		return watchlistapi.RemoveIgnored400JSONResponse{BadRequestJSONResponse: *badReq}, nil
	}
	if !storage.RemoveIgnored(id) {
		return watchlistapi.RemoveIgnored500JSONResponse{ServerErrorJSONResponse: core.NewServerError(core.ApiErrorIgnoredUpdateFailed, "failed to update ignored list")}, nil
	}
	catalogue.ScheduleCalendarSyncAfterMutation(server.RepoPath)
	return watchlistapi.RemoveIgnored204Response{}, nil
}

func (server *WatchlistServer) FullyIgnoreItem(_ context.Context, request watchlistapi.FullyIgnoreItemRequestObject) (watchlistapi.FullyIgnoreItemResponseObject, error) {
	id, badReq := parseRequestID(request.Id)
	if badReq != nil {
		return watchlistapi.FullyIgnoreItem400JSONResponse{BadRequestJSONResponse: *badReq}, nil
	}
	if !storage.FullyIgnoreItem(id) {
		return watchlistapi.FullyIgnoreItem500JSONResponse{ServerErrorJSONResponse: core.NewServerError(core.ApiErrorItemPurgeFailed, "failed to fully ignore item")}, nil
	}
	catalogue.ScheduleCalendarSyncAfterMutation(server.RepoPath)
	return watchlistapi.FullyIgnoreItem200Response{}, nil
}

func (server *WatchlistServer) ListTrash(_ context.Context, _ watchlistapi.ListTrashRequestObject) (watchlistapi.ListTrashResponseObject, error) {
	return watchlistapi.ListTrash200JSONResponse(server.ApiItems(storage.LoadTrash())), nil
}
