// Metadata refresh, batch update and preview endpoints.

package app

import (
	"context"
	"errors"
	"log/slog"
	"time"

	catalogue "github.com/actions-bot-builder/dotfiles/watchlistd/catalogue"
	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	storage "github.com/actions-bot-builder/dotfiles/watchlistd/storage"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
)

func (server *WatchlistServer) RefreshItemMetadata(_ context.Context, request watchlistapi.RefreshItemMetadataRequestObject) (watchlistapi.RefreshItemMetadataResponseObject, error) {
	ctx, cancel := server.jobContext(2 * time.Minute)
	defer cancel()
	id, badReq := parseRequestID(request.Id)
	if badReq != nil {
		return watchlistapi.RefreshItemMetadata404JSONResponse{NotFoundJSONResponse: core.ItemNotFound()}, nil
	}
	item := storage.GetItem(id)
	if item == nil {
		return watchlistapi.RefreshItemMetadata404JSONResponse{NotFoundJSONResponse: core.ItemNotFound()}, nil
	}
	if _, busy := server.RefreshingItems.LoadOrStore(id, struct{}{}); busy {
		return watchlistapi.RefreshItemMetadata200JSONResponse(server.apiItemWithLocalPath(*item)), nil
	}
	defer server.RefreshingItems.Delete(id)
	switch item.Type {
	case core.MediaTypeMovie:
		metadata, err := catalogue.MovieMetadataLookup(ctx, id)
		switch {
		case errors.Is(err, catalogue.ErrOmdbTitleMissing):
			// Nothing to update: the film has no entry upstream, which is not a
			// failed refresh the client should report back to the user.
		case err != nil:
			return watchlistapi.RefreshItemMetadata502JSONResponse{BadGatewayJSONResponse: core.NewBadGateway(core.ApiErrorOmdbRefreshFailed, err.Error())}, nil
		case catalogue.ApplyMovieMetadata(item, metadata):
			if err := storage.SaveItemForRefresh(*item); err != nil {
				return refreshSaveFailure(id, err.Error()), nil
			}
		}
	case core.MediaTypeTV:
		before := core.CloneMediaItem(*item)
		changed, completed := catalogue.RefreshShowTVMazeStatus(ctx, item)
		if completed {
			core.RecordItemChecked(id, time.Now().UTC())
		}
		if changed && !storage.UpdateItemTVMazeMetadata(before, *item) {
			return refreshSaveFailure(id, "failed to save refreshed metadata"), nil
		}
	}
	if refreshed := storage.GetItem(id); refreshed != nil {
		item = refreshed
		// A manual refresh updates the score too; the scheduled pass would
		// otherwise be the only way to see a new one.
		server.ItemRatings.Refresh(ctx, *item)
	}
	return watchlistapi.RefreshItemMetadata200JSONResponse(server.apiItemWithLocalPath(*item)), nil
}

// refreshSaveFailure answers a refresh whose write found no row. Clicking delete
// on the open details panel is enough to reach this: the provider lookup outlives
// the delete, and a 500 there would report an error for a title already gone.
func refreshSaveFailure(id, message string) watchlistapi.RefreshItemMetadataResponseObject {
	if storage.GetItem(id) == nil {
		return watchlistapi.RefreshItemMetadata404JSONResponse{NotFoundJSONResponse: core.ItemNotFound()}
	}
	return watchlistapi.RefreshItemMetadata500JSONResponse{ServerErrorJSONResponse: core.NewServerError(core.ApiErrorItemSaveFailed, message)}
}

// PreviewBatchUpdateShows reports what the next scan would touch without
// starting one, so the desktop dialog shows the daemon's own count instead of
// re-deriving the skip heuristics in C++.

func (server *WatchlistServer) PreviewBatchUpdateShows(_ context.Context, request watchlistapi.PreviewBatchUpdateShowsRequestObject) (watchlistapi.PreviewBatchUpdateShowsResponseObject, error) {
	opts := core.TriggerUpdatesPayload{
		Force:         request.Params.Force,
		IncludeEnded:  request.Params.IncludeEnded,
		IncludeFuture: request.Params.IncludeFuture,
	}
	tracked, candidates := catalogue.BatchUpdateSelection(opts)
	return watchlistapi.PreviewBatchUpdateShows200JSONResponse{
		TrackedCount:  int64(tracked),
		SelectedCount: int64(len(candidates)),
	}, nil
}

func (server *WatchlistServer) BatchUpdateShows(_ context.Context, request watchlistapi.BatchUpdateShowsRequestObject) (watchlistapi.BatchUpdateShowsResponseObject, error) {
	ctx, cancel := server.jobContext(30 * time.Minute)
	defer cancel()
	opts := core.TriggerUpdatesPayload{}
	if request.Body != nil {
		opts.Force = request.Body.Force
		opts.IncludeEnded = request.Body.IncludeEnded
		opts.IncludeFuture = request.Body.IncludeFuture
	}
	updated := catalogue.CheckAllShows(ctx, server.RepoPath, opts)
	return watchlistapi.BatchUpdateShows200JSONResponse{UpdatedCount: int64(updated)}, nil
}

// GetMetadataPreview resolves provider metadata for an item that is not saved
// yet, so clients never call TVMaze or OMDb directly.

func (server *WatchlistServer) GetMetadataPreview(ctx context.Context, request watchlistapi.GetMetadataPreviewRequestObject) (watchlistapi.GetMetadataPreviewResponseObject, error) {
	id := core.CleanID(request.Params.Id)
	if id == "" || !core.MediaIDPattern.MatchString(id) {
		return watchlistapi.GetMetadataPreview400JSONResponse{BadRequestJSONResponse: core.NewBadRequest(core.ApiErrorInvalidMediaID, "id is required and must be provider-prefixed")}, nil
	}
	var mediaType core.MediaType
	if request.Params.Type != nil {
		mediaType = core.MediaType(*request.Params.Type)
	}
	preview, err := catalogue.MetadataPreview(ctx, id, mediaType)
	if err != nil {
		slog.Warn("Watchlist: metadata preview failed", "id", id, "error", err)
		return watchlistapi.GetMetadataPreview502JSONResponse{BadGatewayJSONResponse: core.NewBadGateway(core.ApiErrorMetadataPreviewFailed, err.Error())}, nil
	}
	response := watchlistapi.MetadataPreview{}
	if len(preview.Genres) > 0 {
		genres := preview.Genres
		response.Genres = &genres
	}
	response.Synopsis = preview.Synopsis
	response.PosterUrl = preview.PosterURL
	response.Status = preview.Status
	if preview.TotalUnits != nil {
		total := int64(*preview.TotalUnits)
		response.TotalUnits = &total
	}
	return watchlistapi.GetMetadataPreview200JSONResponse(response), nil
}
