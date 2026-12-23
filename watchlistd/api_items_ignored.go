// Ignore-list and trash endpoints.

package watchlist

import (
	"context"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
)

func (server *watchlistServer) GetIgnoredList(_ context.Context, _ watchlistapi.GetIgnoredListRequestObject) (watchlistapi.GetIgnoredListResponseObject, error) {
	return watchlistapi.GetIgnoredList200JSONResponse(LoadIgnored()), nil
}

func (server *watchlistServer) AddIgnored(_ context.Context, request watchlistapi.AddIgnoredRequestObject) (watchlistapi.AddIgnoredResponseObject, error) {
	id, badReq := parseRequestID(request.Id)
	if badReq != nil {
		return watchlistapi.AddIgnored400JSONResponse{BadRequestJSONResponse: *badReq}, nil
	}
	if !AddIgnored(id) {
		return watchlistapi.AddIgnored500JSONResponse{ServerErrorJSONResponse: newServerError(apiErrorIgnoredUpdateFailed, "failed to update ignored list")}, nil
	}
	scheduleCalendarSync(server.repoPath)
	return watchlistapi.AddIgnored200Response{}, nil
}

func (server *watchlistServer) RemoveIgnored(_ context.Context, request watchlistapi.RemoveIgnoredRequestObject) (watchlistapi.RemoveIgnoredResponseObject, error) {
	id, badReq := parseRequestID(request.Id)
	if badReq != nil {
		return watchlistapi.RemoveIgnored400JSONResponse{BadRequestJSONResponse: *badReq}, nil
	}
	if !RemoveIgnored(id) {
		return watchlistapi.RemoveIgnored500JSONResponse{ServerErrorJSONResponse: newServerError(apiErrorIgnoredUpdateFailed, "failed to update ignored list")}, nil
	}
	scheduleCalendarSync(server.repoPath)
	return watchlistapi.RemoveIgnored204Response{}, nil
}

func (server *watchlistServer) FullyIgnoreItem(_ context.Context, request watchlistapi.FullyIgnoreItemRequestObject) (watchlistapi.FullyIgnoreItemResponseObject, error) {
	id, badReq := parseRequestID(request.Id)
	if badReq != nil {
		return watchlistapi.FullyIgnoreItem400JSONResponse{BadRequestJSONResponse: *badReq}, nil
	}
	if !FullyIgnoreItem(id) {
		return watchlistapi.FullyIgnoreItem500JSONResponse{ServerErrorJSONResponse: newServerError(apiErrorItemPurgeFailed, "failed to fully ignore item")}, nil
	}
	scheduleCalendarSync(server.repoPath)
	return watchlistapi.FullyIgnoreItem200Response{}, nil
}

func (server *watchlistServer) ListTrash(_ context.Context, _ watchlistapi.ListTrashRequestObject) (watchlistapi.ListTrashResponseObject, error) {
	return watchlistapi.ListTrash200JSONResponse(server.apiItems(LoadTrash())), nil
}
