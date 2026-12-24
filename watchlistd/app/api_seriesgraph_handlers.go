// HTTP handlers for per-item SeriesGraph overrides.

package app

import (
	"context"

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	seriesgraph "github.com/actions-bot-builder/dotfiles/watchlistd/seriesgraph"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
)

func (server *WatchlistServer) GetSeriesGraphOverrides(_ context.Context, _ watchlistapi.GetSeriesGraphOverridesRequestObject) (watchlistapi.GetSeriesGraphOverridesResponseObject, error) {
	overrides, err := seriesgraph.LoadSeriesGraphOverrides() //nolint:contextcheck // local-state reads are synchronous file reads.
	if err != nil {
		return watchlistapi.GetSeriesGraphOverrides500JSONResponse{ServerErrorJSONResponse: core.NewServerError(core.ApiErrorItemsUnavailable, err.Error())}, nil
	}
	return watchlistapi.GetSeriesGraphOverrides200JSONResponse{Overrides: overrides}, nil
}

func (server *WatchlistServer) SetSeriesGraphOverride(_ context.Context, request watchlistapi.SetSeriesGraphOverrideRequestObject) (watchlistapi.SetSeriesGraphOverrideResponseObject, error) {
	id, badReq := parseRequestID(request.Id)
	if badReq != nil {
		return watchlistapi.SetSeriesGraphOverride400JSONResponse{BadRequestJSONResponse: *badReq}, nil
	}
	if request.Body == nil || request.Body.ShowId <= 0 {
		return watchlistapi.SetSeriesGraphOverride400JSONResponse{BadRequestJSONResponse: core.NewBadRequest(core.ApiErrorInvalidItemPayload, "show_id must be a positive integer")}, nil
	}
	if err := seriesgraph.SetSeriesGraphOverride(id, request.Body.ShowId); err != nil { //nolint:contextcheck // local-state writes are synchronous file writes.
		return watchlistapi.SetSeriesGraphOverride500JSONResponse{ServerErrorJSONResponse: core.NewServerError(core.ApiErrorItemsUnavailable, err.Error())}, nil
	}
	return watchlistapi.SetSeriesGraphOverride200Response{}, nil
}

func (server *WatchlistServer) ClearSeriesGraphOverride(_ context.Context, request watchlistapi.ClearSeriesGraphOverrideRequestObject) (watchlistapi.ClearSeriesGraphOverrideResponseObject, error) {
	id, badReq := parseRequestID(request.Id)
	if badReq != nil {
		return watchlistapi.ClearSeriesGraphOverride400JSONResponse{BadRequestJSONResponse: *badReq}, nil
	}
	if err := seriesgraph.ClearSeriesGraphOverride(id); err != nil { //nolint:contextcheck // local-state writes are synchronous file writes.
		return watchlistapi.ClearSeriesGraphOverride500JSONResponse{ServerErrorJSONResponse: core.NewServerError(core.ApiErrorItemsUnavailable, err.Error())}, nil
	}
	return watchlistapi.ClearSeriesGraphOverride200Response{}, nil
}
