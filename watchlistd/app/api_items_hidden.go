// Hidden-id endpoints, used by the IMDb userscript independently of the watchlist.

package app

import (
	"context"

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	watchlistpkg "github.com/actions-bot-builder/dotfiles/watchlistd/watchlist"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
)

func (server *WatchlistServer) GetHiddenList(_ context.Context, _ watchlistapi.GetHiddenListRequestObject) (watchlistapi.GetHiddenListResponseObject, error) {
	ids, err := watchlistpkg.LoadHidden()
	if err != nil {
		return watchlistapi.GetHiddenList500JSONResponse{ServerErrorJSONResponse: core.NewServerError(core.ApiErrorHiddenListUnavailable, err.Error())}, nil
	}
	return watchlistapi.GetHiddenList200JSONResponse(ids), nil
}

func (server *WatchlistServer) AddHidden(_ context.Context, request watchlistapi.AddHiddenRequestObject) (watchlistapi.AddHiddenResponseObject, error) {
	id, badReq := parseRequestID(request.Id)
	if badReq != nil {
		return watchlistapi.AddHidden400JSONResponse{BadRequestJSONResponse: *badReq}, nil
	}
	if err := watchlistpkg.SetHidden(id, true); err != nil {
		return watchlistapi.AddHidden500JSONResponse{ServerErrorJSONResponse: core.NewServerError(core.ApiErrorHiddenUpdateFailed, err.Error())}, nil
	}
	return watchlistapi.AddHidden200Response{}, nil
}

func (server *WatchlistServer) RemoveHidden(_ context.Context, request watchlistapi.RemoveHiddenRequestObject) (watchlistapi.RemoveHiddenResponseObject, error) {
	id, badReq := parseRequestID(request.Id)
	if badReq != nil {
		return watchlistapi.RemoveHidden400JSONResponse{BadRequestJSONResponse: *badReq}, nil
	}
	if err := watchlistpkg.SetHidden(id, false); err != nil {
		return watchlistapi.RemoveHidden500JSONResponse{ServerErrorJSONResponse: core.NewServerError(core.ApiErrorHiddenUpdateFailed, err.Error())}, nil
	}
	return watchlistapi.RemoveHidden204Response{}, nil
}
