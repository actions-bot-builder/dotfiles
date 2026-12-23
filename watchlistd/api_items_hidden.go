// Hidden-id endpoints, used by the IMDb userscript independently of the watchlist.

package watchlist

import (
	"context"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
)

func (server *watchlistServer) GetHiddenList(_ context.Context, _ watchlistapi.GetHiddenListRequestObject) (watchlistapi.GetHiddenListResponseObject, error) {
	ids, err := loadHidden()
	if err != nil {
		return watchlistapi.GetHiddenList500JSONResponse{ServerErrorJSONResponse: newServerError(apiErrorHiddenListUnavailable, err.Error())}, nil
	}
	return watchlistapi.GetHiddenList200JSONResponse(ids), nil
}

func (server *watchlistServer) AddHidden(_ context.Context, request watchlistapi.AddHiddenRequestObject) (watchlistapi.AddHiddenResponseObject, error) {
	id, badReq := parseRequestID(request.Id)
	if badReq != nil {
		return watchlistapi.AddHidden400JSONResponse{BadRequestJSONResponse: *badReq}, nil
	}
	if err := setHidden(id, true); err != nil {
		return watchlistapi.AddHidden500JSONResponse{ServerErrorJSONResponse: newServerError(apiErrorHiddenUpdateFailed, err.Error())}, nil
	}
	return watchlistapi.AddHidden200Response{}, nil
}

func (server *watchlistServer) RemoveHidden(_ context.Context, request watchlistapi.RemoveHiddenRequestObject) (watchlistapi.RemoveHiddenResponseObject, error) {
	id, badReq := parseRequestID(request.Id)
	if badReq != nil {
		return watchlistapi.RemoveHidden400JSONResponse{BadRequestJSONResponse: *badReq}, nil
	}
	if err := setHidden(id, false); err != nil {
		return watchlistapi.RemoveHidden500JSONResponse{ServerErrorJSONResponse: newServerError(apiErrorHiddenUpdateFailed, err.Error())}, nil
	}
	return watchlistapi.RemoveHidden204Response{}, nil
}
