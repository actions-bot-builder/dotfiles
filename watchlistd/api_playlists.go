// Playlist endpoints: list, create, delete and membership.

package watchlist

import (
	"context"
	"errors"
	"strings"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
)

// Playlists are stored one file each, so the API speaks in whole playlists:
// a client fetches them all, then asks for the items it wants added or removed.

func (server *watchlistServer) GetPlaylists(_ context.Context, _ watchlistapi.GetPlaylistsRequestObject) (watchlistapi.GetPlaylistsResponseObject, error) {
	stored, err := loadPlaylists()
	if err != nil {
		return watchlistapi.GetPlaylists500JSONResponse{ServerErrorJSONResponse: newServerError(apiErrorPlaylistListUnavailable, err.Error())}, nil
	}
	list := watchlistapi.PlaylistList{Playlists: make([]watchlistapi.Playlist, 0, len(stored))}
	for _, value := range stored {
		list.Playlists = append(list.Playlists, toAPIPlaylist(value))
	}
	return watchlistapi.GetPlaylists200JSONResponse(list), nil
}

func (server *watchlistServer) CreatePlaylist(_ context.Context, request watchlistapi.CreatePlaylistRequestObject) (watchlistapi.CreatePlaylistResponseObject, error) {
	if request.Body == nil || strings.TrimSpace(request.Body.Name) == "" {
		return watchlistapi.CreatePlaylist400JSONResponse{BadRequestJSONResponse: newBadRequest(apiErrorInvalidPlaylistName, "name is required")}, nil
	}
	created, err := createPlaylist(request.Body.Name)
	if errors.Is(err, errPlaylistExists) {
		return watchlistapi.CreatePlaylist409JSONResponse{ConflictJSONResponse: newConflict(apiErrorPlaylistExists, err.Error())}, nil
	}
	if err != nil {
		if errors.Is(err, errInvalidPlaylistName) {
			return watchlistapi.CreatePlaylist400JSONResponse{BadRequestJSONResponse: newBadRequest(apiErrorInvalidPlaylistName, err.Error())}, nil
		}
		return watchlistapi.CreatePlaylist500JSONResponse{ServerErrorJSONResponse: newServerError(apiErrorPlaylistSaveFailed, err.Error())}, nil
	}
	return watchlistapi.CreatePlaylist201JSONResponse(toAPIPlaylist(created)), nil
}

func (server *watchlistServer) DeletePlaylist(_ context.Context, request watchlistapi.DeletePlaylistRequestObject) (watchlistapi.DeletePlaylistResponseObject, error) {
	err := deletePlaylist(request.Name)
	if err != nil && errors.Is(err, errPlaylistNotFound) {
		return watchlistapi.DeletePlaylist404JSONResponse{NotFoundJSONResponse: newNotFound(apiErrorPlaylistNotFound, err.Error())}, nil
	}
	if err != nil {
		if errors.Is(err, errInvalidPlaylistName) {
			return watchlistapi.DeletePlaylist400JSONResponse{BadRequestJSONResponse: newBadRequest(apiErrorInvalidPlaylistName, err.Error())}, nil
		}
		return watchlistapi.DeletePlaylist500JSONResponse{ServerErrorJSONResponse: newServerError(apiErrorPlaylistSaveFailed, err.Error())}, nil
	}
	return watchlistapi.DeletePlaylist204Response{}, nil
}

func (server *watchlistServer) SetPlaylistItems(_ context.Context, request watchlistapi.SetPlaylistItemsRequestObject) (watchlistapi.SetPlaylistItemsResponseObject, error) {
	if request.Body == nil {
		return watchlistapi.SetPlaylistItems400JSONResponse{BadRequestJSONResponse: newBadRequest(apiErrorInvalidPlaylistPayload, "a body is required")}, nil
	}
	updated, err := setPlaylistItems(request.Name, request.Body.ItemIds, request.Body.Present)
	if errors.Is(err, errPlaylistNotFound) {
		return watchlistapi.SetPlaylistItems404JSONResponse{NotFoundJSONResponse: newNotFound(apiErrorPlaylistNotFound, err.Error())}, nil
	}
	if err != nil {
		if errors.Is(err, errInvalidPlaylistName) || errors.Is(err, errInvalidPlaylistItem) {
			return watchlistapi.SetPlaylistItems400JSONResponse{BadRequestJSONResponse: newBadRequest(apiErrorInvalidPlaylistPayload, err.Error())}, nil
		}
		return watchlistapi.SetPlaylistItems500JSONResponse{ServerErrorJSONResponse: newServerError(apiErrorPlaylistSaveFailed, err.Error())}, nil
	}
	return watchlistapi.SetPlaylistItems200JSONResponse(toAPIPlaylist(updated)), nil
}

func toAPIPlaylist(value playlist) watchlistapi.Playlist {
	ids := value.ItemIDs
	if ids == nil {
		ids = []string{}
	}
	return watchlistapi.Playlist{Name: value.Name, ItemIds: ids}
}
