// Stores and loads per-item SeriesGraph show overrides.

package watchlist

import (
	"context"
	"errors"
	"strings"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
)

func seriesGraphOverrideForItem(id string) int64 {
	state := loadLocalState(getBaseDir())
	return state.SeriesGraphOverrides[cleanID(id)]
}

func loadSeriesGraphOverrides() (map[string]int64, error) {
	var overrides map[string]int64
	_, err := withStorageLockErr(func() (struct{}, error) {
		state := loadLocalState(getBaseDir())
		overrides = make(map[string]int64, len(state.SeriesGraphOverrides))
		for id, showID := range state.SeriesGraphOverrides {
			if strings.TrimSpace(id) != "" && showID > 0 {
				overrides[id] = showID
			}
		}
		return struct{}{}, nil
	})
	return overrides, err
}

func setSeriesGraphOverride(id string, showID int64) error {
	id = cleanID(id)
	if id == "" || showID <= 0 {
		return errors.New("watchlist id and positive show id are required")
	}
	_, err := withStorageLockErr(func() (struct{}, error) {
		baseDir := getBaseDir()
		state := loadLocalState(baseDir)
		if state.SeriesGraphOverrides == nil {
			state.SeriesGraphOverrides = make(map[string]int64)
		}
		state.SeriesGraphOverrides[id] = showID
		return struct{}{}, saveLocalState(baseDir, state)
	})
	return err
}

func clearSeriesGraphOverride(id string) error {
	id = cleanID(id)
	if id == "" {
		return errors.New("watchlist id is required")
	}
	_, err := withStorageLockErr(func() (struct{}, error) {
		baseDir := getBaseDir()
		state := loadLocalState(baseDir)
		if _, found := state.SeriesGraphOverrides[id]; !found {
			return struct{}{}, nil
		}
		delete(state.SeriesGraphOverrides, id)
		return struct{}{}, saveLocalState(baseDir, state)
	})
	return err
}

func (server *watchlistServer) GetSeriesGraphOverrides(_ context.Context, _ watchlistapi.GetSeriesGraphOverridesRequestObject) (watchlistapi.GetSeriesGraphOverridesResponseObject, error) {
	overrides, err := loadSeriesGraphOverrides() //nolint:contextcheck // local-state reads are synchronous file reads.
	if err != nil {
		return watchlistapi.GetSeriesGraphOverrides500JSONResponse{ServerErrorJSONResponse: newServerError(apiErrorItemsUnavailable, err.Error())}, nil
	}
	return watchlistapi.GetSeriesGraphOverrides200JSONResponse{Overrides: overrides}, nil
}

func (server *watchlistServer) SetSeriesGraphOverride(_ context.Context, request watchlistapi.SetSeriesGraphOverrideRequestObject) (watchlistapi.SetSeriesGraphOverrideResponseObject, error) {
	id, badReq := parseRequestID(request.Id)
	if badReq != nil {
		return watchlistapi.SetSeriesGraphOverride400JSONResponse{BadRequestJSONResponse: *badReq}, nil
	}
	if request.Body == nil || request.Body.ShowId <= 0 {
		return watchlistapi.SetSeriesGraphOverride400JSONResponse{BadRequestJSONResponse: newBadRequest(apiErrorInvalidItemPayload, "show_id must be a positive integer")}, nil
	}
	if err := setSeriesGraphOverride(id, request.Body.ShowId); err != nil { //nolint:contextcheck // local-state writes are synchronous file writes.
		return watchlistapi.SetSeriesGraphOverride500JSONResponse{ServerErrorJSONResponse: newServerError(apiErrorItemsUnavailable, err.Error())}, nil
	}
	return watchlistapi.SetSeriesGraphOverride200Response{}, nil
}

func (server *watchlistServer) ClearSeriesGraphOverride(_ context.Context, request watchlistapi.ClearSeriesGraphOverrideRequestObject) (watchlistapi.ClearSeriesGraphOverrideResponseObject, error) {
	id, badReq := parseRequestID(request.Id)
	if badReq != nil {
		return watchlistapi.ClearSeriesGraphOverride400JSONResponse{BadRequestJSONResponse: *badReq}, nil
	}
	if err := clearSeriesGraphOverride(id); err != nil { //nolint:contextcheck // local-state writes are synchronous file writes.
		return watchlistapi.ClearSeriesGraphOverride500JSONResponse{ServerErrorJSONResponse: newServerError(apiErrorItemsUnavailable, err.Error())}, nil
	}
	return watchlistapi.ClearSeriesGraphOverride200Response{}, nil
}
