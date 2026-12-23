// Item progress, backlog, notes and tags endpoints.

package watchlist

import (
	"context"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
)

func (server *watchlistServer) SetProgress(_ context.Context, request watchlistapi.SetProgressRequestObject) (watchlistapi.SetProgressResponseObject, error) {
	id, badReq := parseRequestID(request.Id)
	if badReq != nil {
		return watchlistapi.SetProgress400JSONResponse{BadRequestJSONResponse: *badReq}, nil
	}
	if request.Body == nil {
		return watchlistapi.SetProgress400JSONResponse{BadRequestJSONResponse: newBadRequest(apiErrorInvalidProgressPayload, msgRequestBodyRequired)}, nil
	}
	progress, err := contractUnitPtr(request.Body.Progress, contractUnitFieldProgress)
	if err != nil {
		return watchlistapi.SetProgress400JSONResponse{BadRequestJSONResponse: newBadRequest(apiErrorInvalidProgressPayload, err.Error())}, nil
	}
	payload := SetProgressPayload{
		Progress:    progress,
		Completed:   request.Body.Completed,
		CompletedAt: request.Body.CompletedAt,
	}
	if err := SetProgress(id, payload); err != nil {
		return itemMutationResult[watchlistapi.SetProgressResponseObject](err,
			watchlistapi.SetProgress404JSONResponse{NotFoundJSONResponse: itemNotFound()},
			watchlistapi.SetProgress500JSONResponse{ServerErrorJSONResponse: itemSaveFailed(err)}), nil
	}
	scheduleCalendarSync(server.repoPath)
	return watchlistapi.SetProgress200Response{}, nil
}

func (server *watchlistServer) ClearProgress(_ context.Context, request watchlistapi.ClearProgressRequestObject) (watchlistapi.ClearProgressResponseObject, error) {
	id, badReq := parseRequestID(request.Id)
	if badReq != nil {
		return watchlistapi.ClearProgress400JSONResponse{BadRequestJSONResponse: *badReq}, nil
	}
	if err := ClearProgress(id); err != nil {
		return itemMutationResult[watchlistapi.ClearProgressResponseObject](err,
			watchlistapi.ClearProgress404JSONResponse{NotFoundJSONResponse: itemNotFound()},
			watchlistapi.ClearProgress500JSONResponse{ServerErrorJSONResponse: itemSaveFailed(err)}), nil
	}
	scheduleCalendarSync(server.repoPath)
	return watchlistapi.ClearProgress200Response{}, nil
}

func (server *watchlistServer) SetBacklog(_ context.Context, request watchlistapi.SetBacklogRequestObject) (watchlistapi.SetBacklogResponseObject, error) {
	id, badReq := parseRequestID(request.Id)
	if badReq != nil {
		return watchlistapi.SetBacklog400JSONResponse{BadRequestJSONResponse: *badReq}, nil
	}
	if request.Body == nil {
		return watchlistapi.SetBacklog400JSONResponse{BadRequestJSONResponse: newBadRequest(apiErrorInvalidBacklogPayload, msgRequestBodyRequired)}, nil
	}
	backlog := request.Body.Backlog
	payload := UpdateBacklogPayload{Backlog: &backlog}
	if err := SetBacklog(id, payload); err != nil {
		return itemMutationResult[watchlistapi.SetBacklogResponseObject](err,
			watchlistapi.SetBacklog404JSONResponse{NotFoundJSONResponse: itemNotFound()},
			watchlistapi.SetBacklog500JSONResponse{ServerErrorJSONResponse: itemSaveFailed(err)}), nil
	}
	return watchlistapi.SetBacklog200Response{}, nil
}

func (server *watchlistServer) UpdateNotes(_ context.Context, request watchlistapi.UpdateNotesRequestObject) (watchlistapi.UpdateNotesResponseObject, error) {
	id, badReq := parseRequestID(request.Id)
	if badReq != nil {
		return watchlistapi.UpdateNotes400JSONResponse{BadRequestJSONResponse: *badReq}, nil
	}
	if request.Body == nil {
		return watchlistapi.UpdateNotes400JSONResponse{BadRequestJSONResponse: newBadRequest(apiErrorInvalidNotesPayload, "notes is required; send an empty string to clear")}, nil
	}
	notes := request.Body.Notes
	if err := UpdateNotes(id, UpdateNotesPayload{Notes: notes}); err != nil {
		return itemMutationResult[watchlistapi.UpdateNotesResponseObject](err,
			watchlistapi.UpdateNotes404JSONResponse{NotFoundJSONResponse: itemNotFound()},
			watchlistapi.UpdateNotes500JSONResponse{ServerErrorJSONResponse: itemSaveFailed(err)}), nil
	}
	return watchlistapi.UpdateNotes200Response{}, nil
}

func (server *watchlistServer) UpdateTags(_ context.Context, request watchlistapi.UpdateTagsRequestObject) (watchlistapi.UpdateTagsResponseObject, error) {
	id, badReq := parseRequestID(request.Id)
	if badReq != nil {
		return watchlistapi.UpdateTags400JSONResponse{BadRequestJSONResponse: *badReq}, nil
	}
	if request.Body == nil {
		return watchlistapi.UpdateTags400JSONResponse{BadRequestJSONResponse: newBadRequest(apiErrorInvalidTagsPayload, "tags is required; send an empty array to clear")}, nil
	}
	tags := request.Body.Tags
	if err := UpdateTags(id, UpdateTagsPayload{Tags: tags}); err != nil {
		return itemMutationResult[watchlistapi.UpdateTagsResponseObject](err,
			watchlistapi.UpdateTags404JSONResponse{NotFoundJSONResponse: itemNotFound()},
			watchlistapi.UpdateTags500JSONResponse{ServerErrorJSONResponse: itemSaveFailed(err)}), nil
	}
	return watchlistapi.UpdateTags200Response{}, nil
}
