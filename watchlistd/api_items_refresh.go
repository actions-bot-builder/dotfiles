// Metadata refresh, batch update and preview endpoints.

package watchlist

import (
	"context"
	"errors"
	"log/slog"
	"time"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
)

func (server *watchlistServer) RefreshItemMetadata(_ context.Context, request watchlistapi.RefreshItemMetadataRequestObject) (watchlistapi.RefreshItemMetadataResponseObject, error) {
	ctx, cancel := server.jobContext(2 * time.Minute)
	defer cancel()
	id, badReq := parseRequestID(request.Id)
	if badReq != nil {
		return watchlistapi.RefreshItemMetadata404JSONResponse{NotFoundJSONResponse: itemNotFound()}, nil
	}
	item := GetItem(id)
	if item == nil {
		return watchlistapi.RefreshItemMetadata404JSONResponse{NotFoundJSONResponse: itemNotFound()}, nil
	}
	if _, busy := server.refreshingItems.LoadOrStore(id, struct{}{}); busy {
		return watchlistapi.RefreshItemMetadata200JSONResponse(server.apiItemWithLocalPath(*item)), nil
	}
	defer server.refreshingItems.Delete(id)
	switch item.Type {
	case MediaTypeMovie:
		metadata, err := movieMetadataLookup(ctx, id)
		switch {
		case errors.Is(err, errOmdbTitleMissing):
			// Nothing to update: the film has no entry upstream, which is not a
			// failed refresh the client should report back to the user.
		case err != nil:
			return watchlistapi.RefreshItemMetadata502JSONResponse{BadGatewayJSONResponse: newBadGateway(apiErrorOmdbRefreshFailed, err.Error())}, nil
		case applyMovieMetadata(item, metadata):
			if err := saveItemForRefresh(*item); err != nil {
				return refreshSaveFailure(id, err.Error()), nil
			}
		}
	case MediaTypeTV:
		before := cloneMediaItem(*item)
		changed, completed := refreshShowTVMaze(ctx, item)
		if completed {
			RecordItemChecked(id, time.Now().UTC())
		}
		if changed && !updateItemTVMazeMetadata(before, *item) {
			return refreshSaveFailure(id, "failed to save refreshed metadata"), nil
		}
	}
	if refreshed := GetItem(id); refreshed != nil {
		item = refreshed
		// A manual refresh updates the score too; the scheduled pass would
		// otherwise be the only way to see a new one.
		server.itemRatings.refresh(ctx, *item)
	}
	return watchlistapi.RefreshItemMetadata200JSONResponse(server.apiItemWithLocalPath(*item)), nil
}

// refreshSaveFailure answers a refresh whose write found no row. Clicking delete
// on the open details panel is enough to reach this: the provider lookup outlives
// the delete, and a 500 there would report an error for a title already gone.
func refreshSaveFailure(id, message string) watchlistapi.RefreshItemMetadataResponseObject {
	if GetItem(id) == nil {
		return watchlistapi.RefreshItemMetadata404JSONResponse{NotFoundJSONResponse: itemNotFound()}
	}
	return watchlistapi.RefreshItemMetadata500JSONResponse{ServerErrorJSONResponse: newServerError(apiErrorItemSaveFailed, message)}
}

// PreviewBatchUpdateShows reports what the next scan would touch without
// starting one, so the desktop dialog shows the daemon's own count instead of
// re-deriving the skip heuristics in C++.

func (server *watchlistServer) PreviewBatchUpdateShows(_ context.Context, request watchlistapi.PreviewBatchUpdateShowsRequestObject) (watchlistapi.PreviewBatchUpdateShowsResponseObject, error) {
	opts := TriggerUpdatesPayload{
		Force:         request.Params.Force,
		IncludeEnded:  request.Params.IncludeEnded,
		IncludeFuture: request.Params.IncludeFuture,
	}
	tracked, candidates := batchUpdateSelection(opts)
	return watchlistapi.PreviewBatchUpdateShows200JSONResponse{
		TrackedCount:  int64(tracked),
		SelectedCount: int64(len(candidates)),
	}, nil
}

func (server *watchlistServer) BatchUpdateShows(_ context.Context, request watchlistapi.BatchUpdateShowsRequestObject) (watchlistapi.BatchUpdateShowsResponseObject, error) {
	ctx, cancel := server.jobContext(30 * time.Minute)
	defer cancel()
	opts := TriggerUpdatesPayload{}
	if request.Body != nil {
		opts.Force = request.Body.Force
		opts.IncludeEnded = request.Body.IncludeEnded
		opts.IncludeFuture = request.Body.IncludeFuture
	}
	updated := CheckAllShows(ctx, server.repoPath, opts)
	return watchlistapi.BatchUpdateShows200JSONResponse{UpdatedCount: int64(updated)}, nil
}

// GetMetadataPreview resolves provider metadata for an item that is not saved
// yet, so clients never call TVMaze or OMDb directly.

func (server *watchlistServer) GetMetadataPreview(ctx context.Context, request watchlistapi.GetMetadataPreviewRequestObject) (watchlistapi.GetMetadataPreviewResponseObject, error) {
	id := cleanID(request.Params.Id)
	if id == "" || !mediaIDPattern.MatchString(id) {
		return watchlistapi.GetMetadataPreview400JSONResponse{BadRequestJSONResponse: newBadRequest(apiErrorInvalidMediaID, "id is required and must be provider-prefixed")}, nil
	}
	var mediaType MediaType
	if request.Params.Type != nil {
		mediaType = MediaType(*request.Params.Type)
	}
	preview, err := metadataPreview(ctx, id, mediaType)
	if err != nil {
		slog.Warn("Watchlist: metadata preview failed", "id", id, "error", err)
		return watchlistapi.GetMetadataPreview502JSONResponse{BadGatewayJSONResponse: newBadGateway(apiErrorMetadataPreviewFailed, err.Error())}, nil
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
