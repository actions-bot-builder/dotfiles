// Item progress, backlog, notes and tags endpoints.

package app

import (
	"context"

	catalogue "github.com/actions-bot-builder/dotfiles/watchlistd/catalogue"
	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	storage "github.com/actions-bot-builder/dotfiles/watchlistd/storage"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
)

func (server *WatchlistServer) SetProgress(_ context.Context, request watchlistapi.SetProgressRequestObject) (watchlistapi.SetProgressResponseObject, error) {
	id, badReq := parseRequestID(request.Id)
	if badReq != nil {
		return watchlistapi.SetProgress400JSONResponse{BadRequestJSONResponse: *badReq}, nil
	}
	if request.Body == nil {
		return watchlistapi.SetProgress400JSONResponse{BadRequestJSONResponse: core.NewBadRequest(core.ApiErrorInvalidProgressPayload, core.MsgRequestBodyRequired)}, nil
	}
	progress, err := ContractUnitPtr(request.Body.Progress, ContractUnitFieldProgress)
	if err != nil {
		return watchlistapi.SetProgress400JSONResponse{BadRequestJSONResponse: core.NewBadRequest(core.ApiErrorInvalidProgressPayload, err.Error())}, nil
	}
	payload := core.SetProgressPayload{
		Progress:    progress,
		Completed:   request.Body.Completed,
		CompletedAt: request.Body.CompletedAt,
	}
	if err := storage.SetProgress(id, payload); err != nil {
		return itemMutationResult[watchlistapi.SetProgressResponseObject](err,
			watchlistapi.SetProgress404JSONResponse{NotFoundJSONResponse: core.ItemNotFound()},
			watchlistapi.SetProgress500JSONResponse{ServerErrorJSONResponse: core.ItemSaveFailed(err)}), nil
	}
	catalogue.ScheduleCalendarSyncAfterMutation(server.RepoPath)
	return watchlistapi.SetProgress200Response{}, nil
}

func (server *WatchlistServer) ClearProgress(_ context.Context, request watchlistapi.ClearProgressRequestObject) (watchlistapi.ClearProgressResponseObject, error) {
	id, badReq := parseRequestID(request.Id)
	if badReq != nil {
		return watchlistapi.ClearProgress400JSONResponse{BadRequestJSONResponse: *badReq}, nil
	}
	if err := storage.ClearProgress(id); err != nil {
		return itemMutationResult[watchlistapi.ClearProgressResponseObject](err,
			watchlistapi.ClearProgress404JSONResponse{NotFoundJSONResponse: core.ItemNotFound()},
			watchlistapi.ClearProgress500JSONResponse{ServerErrorJSONResponse: core.ItemSaveFailed(err)}), nil
	}
	catalogue.ScheduleCalendarSyncAfterMutation(server.RepoPath)
	return watchlistapi.ClearProgress200Response{}, nil
}

func (server *WatchlistServer) SetBacklog(_ context.Context, request watchlistapi.SetBacklogRequestObject) (watchlistapi.SetBacklogResponseObject, error) {
	id, badReq := parseRequestID(request.Id)
	if badReq != nil {
		return watchlistapi.SetBacklog400JSONResponse{BadRequestJSONResponse: *badReq}, nil
	}
	if request.Body == nil {
		return watchlistapi.SetBacklog400JSONResponse{BadRequestJSONResponse: core.NewBadRequest(core.ApiErrorInvalidBacklogPayload, core.MsgRequestBodyRequired)}, nil
	}
	backlog := request.Body.Backlog
	payload := core.UpdateBacklogPayload{Backlog: &backlog}
	if err := storage.SetBacklog(id, payload); err != nil {
		return itemMutationResult[watchlistapi.SetBacklogResponseObject](err,
			watchlistapi.SetBacklog404JSONResponse{NotFoundJSONResponse: core.ItemNotFound()},
			watchlistapi.SetBacklog500JSONResponse{ServerErrorJSONResponse: core.ItemSaveFailed(err)}), nil
	}
	return watchlistapi.SetBacklog200Response{}, nil
}

func (server *WatchlistServer) UpdateNotes(_ context.Context, request watchlistapi.UpdateNotesRequestObject) (watchlistapi.UpdateNotesResponseObject, error) {
	id, badReq := parseRequestID(request.Id)
	if badReq != nil {
		return watchlistapi.UpdateNotes400JSONResponse{BadRequestJSONResponse: *badReq}, nil
	}
	if request.Body == nil {
		return watchlistapi.UpdateNotes400JSONResponse{BadRequestJSONResponse: core.NewBadRequest(core.ApiErrorInvalidNotesPayload, "notes is required; send an empty string to clear")}, nil
	}
	notes := request.Body.Notes
	if err := storage.UpdateNotes(id, core.UpdateNotesPayload{Notes: notes}); err != nil {
		return itemMutationResult[watchlistapi.UpdateNotesResponseObject](err,
			watchlistapi.UpdateNotes404JSONResponse{NotFoundJSONResponse: core.ItemNotFound()},
			watchlistapi.UpdateNotes500JSONResponse{ServerErrorJSONResponse: core.ItemSaveFailed(err)}), nil
	}
	return watchlistapi.UpdateNotes200Response{}, nil
}

func (server *WatchlistServer) UpdateTags(_ context.Context, request watchlistapi.UpdateTagsRequestObject) (watchlistapi.UpdateTagsResponseObject, error) {
	id, badReq := parseRequestID(request.Id)
	if badReq != nil {
		return watchlistapi.UpdateTags400JSONResponse{BadRequestJSONResponse: *badReq}, nil
	}
	if request.Body == nil {
		return watchlistapi.UpdateTags400JSONResponse{BadRequestJSONResponse: core.NewBadRequest(core.ApiErrorInvalidTagsPayload, "tags is required; send an empty array to clear")}, nil
	}
	tags := request.Body.Tags
	if err := storage.UpdateTags(id, core.UpdateTagsPayload{Tags: tags}); err != nil {
		return itemMutationResult[watchlistapi.UpdateTagsResponseObject](err,
			watchlistapi.UpdateTags404JSONResponse{NotFoundJSONResponse: core.ItemNotFound()},
			watchlistapi.UpdateTags500JSONResponse{ServerErrorJSONResponse: core.ItemSaveFailed(err)}), nil
	}
	return watchlistapi.UpdateTags200Response{}, nil
}
