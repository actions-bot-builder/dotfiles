// Playlist endpoints: list, create, delete and membership.

package app

import (
	"context"
	"errors"
	"strings"

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	watchlistpkg "github.com/actions-bot-builder/dotfiles/watchlistd/watchlist"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
)

// Playlists are stored one file each, so the API speaks in whole playlists:
// a client fetches them all, then asks for the items it wants added or removed.

func (server *WatchlistServer) GetPlaylists(_ context.Context, _ watchlistapi.GetPlaylistsRequestObject) (watchlistapi.GetPlaylistsResponseObject, error) {
	stored, err := watchlistpkg.LoadPlaylists()
	if err != nil {
		return watchlistapi.GetPlaylists500JSONResponse{ServerErrorJSONResponse: core.NewServerError(core.ApiErrorPlaylistListUnavailable, err.Error())}, nil
	}
	list := watchlistapi.PlaylistList{Playlists: make([]watchlistapi.Playlist, 0, len(stored))}
	for _, value := range stored {
		list.Playlists = append(list.Playlists, toAPIPlaylist(value))
	}
	return watchlistapi.GetPlaylists200JSONResponse(list), nil
}

func (server *WatchlistServer) CreatePlaylist(_ context.Context, request watchlistapi.CreatePlaylistRequestObject) (watchlistapi.CreatePlaylistResponseObject, error) {
	if request.Body == nil || strings.TrimSpace(request.Body.Name) == "" {
		return watchlistapi.CreatePlaylist400JSONResponse{BadRequestJSONResponse: core.NewBadRequest(core.ApiErrorInvalidPlaylistName, "name is required")}, nil
	}
	created, err := watchlistpkg.CreatePlaylist(request.Body.Name)
	if errors.Is(err, watchlistpkg.ErrPlaylistExists) {
		return watchlistapi.CreatePlaylist409JSONResponse{ConflictJSONResponse: core.NewConflict(core.ApiErrorPlaylistExists, err.Error())}, nil
	}
	if err != nil {
		if errors.Is(err, watchlistpkg.ErrInvalidPlaylistName) {
			return watchlistapi.CreatePlaylist400JSONResponse{BadRequestJSONResponse: core.NewBadRequest(core.ApiErrorInvalidPlaylistName, err.Error())}, nil
		}
		return watchlistapi.CreatePlaylist500JSONResponse{ServerErrorJSONResponse: core.NewServerError(core.ApiErrorPlaylistSaveFailed, err.Error())}, nil
	}
	return watchlistapi.CreatePlaylist201JSONResponse(toAPIPlaylist(created)), nil
}

func (server *WatchlistServer) DeletePlaylist(_ context.Context, request watchlistapi.DeletePlaylistRequestObject) (watchlistapi.DeletePlaylistResponseObject, error) {
	err := watchlistpkg.DeletePlaylist(request.Name)
	if err != nil && errors.Is(err, watchlistpkg.ErrPlaylistNotFound) {
		return watchlistapi.DeletePlaylist404JSONResponse{NotFoundJSONResponse: core.NewNotFound(core.ApiErrorPlaylistNotFound, err.Error())}, nil
	}
	if err != nil {
		if errors.Is(err, watchlistpkg.ErrInvalidPlaylistName) {
			return watchlistapi.DeletePlaylist400JSONResponse{BadRequestJSONResponse: core.NewBadRequest(core.ApiErrorInvalidPlaylistName, err.Error())}, nil
		}
		return watchlistapi.DeletePlaylist500JSONResponse{ServerErrorJSONResponse: core.NewServerError(core.ApiErrorPlaylistSaveFailed, err.Error())}, nil
	}
	return watchlistapi.DeletePlaylist204Response{}, nil
}

func (server *WatchlistServer) SetPlaylistItems(_ context.Context, request watchlistapi.SetPlaylistItemsRequestObject) (watchlistapi.SetPlaylistItemsResponseObject, error) {
	if request.Body == nil {
		return watchlistapi.SetPlaylistItems400JSONResponse{BadRequestJSONResponse: core.NewBadRequest(core.ApiErrorInvalidPlaylistPayload, "a body is required")}, nil
	}
	updated, err := watchlistpkg.SetPlaylistItems(request.Name, request.Body.ItemIds, request.Body.Present)
	if errors.Is(err, watchlistpkg.ErrPlaylistNotFound) {
		return watchlistapi.SetPlaylistItems404JSONResponse{NotFoundJSONResponse: core.NewNotFound(core.ApiErrorPlaylistNotFound, err.Error())}, nil
	}
	if err != nil {
		if errors.Is(err, watchlistpkg.ErrInvalidPlaylistName) || errors.Is(err, watchlistpkg.ErrInvalidPlaylistItem) {
			return watchlistapi.SetPlaylistItems400JSONResponse{BadRequestJSONResponse: core.NewBadRequest(core.ApiErrorInvalidPlaylistPayload, err.Error())}, nil
		}
		return watchlistapi.SetPlaylistItems500JSONResponse{ServerErrorJSONResponse: core.NewServerError(core.ApiErrorPlaylistSaveFailed, err.Error())}, nil
	}
	return watchlistapi.SetPlaylistItems200JSONResponse(toAPIPlaylist(updated)), nil
}

func toAPIPlaylist(value watchlistpkg.Playlist) watchlistapi.Playlist {
	ids := value.ItemIDs
	if ids == nil {
		ids = []string{}
	}
	return watchlistapi.Playlist{Name: value.Name, ItemIds: ids}
}
