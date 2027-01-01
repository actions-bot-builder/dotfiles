// Torrent metadata and search routes backed by the generated API contract.

package app

import (
	"context"
	"errors"
	"mime"
	"net/http"

	streaming "github.com/actions-bot-builder/dotfiles/watchlistd/streaming"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
	"github.com/samber/lo"
)

const (
	torrentServiceUnavailableMessage = "torrent streaming is unavailable"
	torrentSearchUnavailableMessage  = "torrent search is unavailable"
)

func limitTorrentUpload(next http.Handler) http.Handler {
	return http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		if r.Method == http.MethodPost && r.URL.Path == "/api/torrents" {
			mediaType, _, err := mime.ParseMediaType(r.Header.Get("Content-Type"))
			if err != nil || (mediaType != "application/json" && mediaType != "multipart/form-data") {
				streaming.WriteTorrentError(w, http.StatusUnsupportedMediaType,
					errors.New("Content-Type must be application/json or multipart/form-data"))
				return
			}
			r.Body = http.MaxBytesReader(w, r.Body, streaming.TorrentUploadLimit)
		}
		next.ServeHTTP(w, r)
	})
}

func (server *WatchlistServer) ListTorrents(_ context.Context, _ watchlistapi.ListTorrentsRequestObject) (watchlistapi.ListTorrentsResponseObject, error) {
	if server.Torrents == nil {
		return watchlistapi.ListTorrents503JSONResponse(torrentAPIError(torrentServiceUnavailableMessage)), nil
	}
	streams := server.Torrents.List()
	statuses := make([]streaming.TorrentStatus, 0, len(streams))
	for _, stream := range streams {
		statuses = append(statuses, stream.Status())
	}
	return watchlistapi.ListTorrents200JSONResponse(apiTorrentStatusList(statuses)), nil
}

func (server *WatchlistServer) AddTorrent(_ context.Context, request watchlistapi.AddTorrentRequestObject) (watchlistapi.AddTorrentResponseObject, error) {
	if server.Torrents == nil {
		return watchlistapi.AddTorrent503JSONResponse(torrentAPIError(torrentServiceUnavailableMessage)), nil
	}
	if request.JSONBody == nil && request.MultipartBody == nil {
		return watchlistapi.AddTorrent400JSONResponse{
			TorrentBadRequestJSONResponse: torrentBadRequestError("request body is empty"),
		}, nil
	}

	var (
		stream *streaming.TorrentStream
		err    error
	)
	switch {
	case request.JSONBody != nil:
		stream, err = server.Torrents.AddSource(request.JSONBody.Source,
			lo.FromPtr(request.JSONBody.Title))
	case request.MultipartBody != nil:
		stream, err = server.Torrents.AddUploadedTorrent(request.MultipartBody,
			lo.FromPtr(request.Params.Title))
	}
	if err != nil {
		return watchlistapi.AddTorrent400JSONResponse{
			TorrentBadRequestJSONResponse: torrentBadRequestError(err.Error()),
		}, nil
	}
	if stream == nil {
		return watchlistapi.AddTorrent503JSONResponse(
			torrentAPIError("torrent service returned no stream"),
		), nil
	}
	return watchlistapi.AddTorrent200JSONResponse(ApiTorrentStatus(stream.Status())), nil
}

func (server *WatchlistServer) GetTorrent(_ context.Context, request watchlistapi.GetTorrentRequestObject) (watchlistapi.GetTorrentResponseObject, error) {
	if server.Torrents == nil {
		return watchlistapi.GetTorrent503JSONResponse(torrentAPIError(torrentServiceUnavailableMessage)), nil
	}
	stream := server.Torrents.Get(request.Hash)
	if stream == nil {
		return watchlistapi.GetTorrent404JSONResponse(torrentAPIError(streaming.ErrTorrentUnknown.Error())), nil
	}
	stream.Touch()
	return watchlistapi.GetTorrent200JSONResponse(ApiTorrentStatus(stream.Status())), nil
}

func (server *WatchlistServer) DropTorrent(_ context.Context, request watchlistapi.DropTorrentRequestObject) (watchlistapi.DropTorrentResponseObject, error) {
	if server.Torrents == nil {
		return watchlistapi.DropTorrent503JSONResponse(torrentAPIError(torrentServiceUnavailableMessage)), nil
	}
	if !server.Torrents.Drop(request.Hash) {
		return watchlistapi.DropTorrent404JSONResponse(torrentAPIError(streaming.ErrTorrentUnknown.Error())), nil
	}
	return watchlistapi.DropTorrent204Response{}, nil
}

func (server *WatchlistServer) SearchTorrents(ctx context.Context, request watchlistapi.SearchTorrentsRequestObject) (watchlistapi.SearchTorrentsResponseObject, error) {
	if server.TorrentSearch == nil {
		return watchlistapi.SearchTorrents503JSONResponse(torrentAPIError(torrentSearchUnavailableMessage)), nil
	}
	results, warnings, err := server.TorrentSearch.Search(ctx,
		lo.FromPtr(request.Params.Q), lo.FromPtr(request.Params.Engine))
	if err != nil {
		return watchlistapi.SearchTorrents400JSONResponse{
			TorrentBadRequestJSONResponse: torrentBadRequestError(err.Error()),
		}, nil
	}
	if warnings == nil {
		warnings = []string{}
	}
	return watchlistapi.SearchTorrents200JSONResponse(ApiTorrentSearchResponse(
		streaming.TorrentSearchResponse{Results: results, Warnings: warnings})), nil
}

func torrentAPIError(message string) watchlistapi.TorrentErrorResponse {
	return watchlistapi.TorrentErrorResponse{Error: message}
}

func torrentBadRequestError(message string) watchlistapi.TorrentBadRequestJSONResponse {
	return watchlistapi.TorrentBadRequestJSONResponse(torrentAPIError(message))
}

func ApiTorrentStatus(status streaming.TorrentStatus) watchlistapi.TorrentStatus {
	var name, title *string
	if status.Name != "" {
		name = &status.Name
	}
	if status.Title != "" {
		title = &status.Title
	}
	var fileStats *[]watchlistapi.TorrentFileStatus
	if status.Files != nil {
		files := make([]watchlistapi.TorrentFileStatus, len(status.Files))
		for i, file := range status.Files {
			files[i] = watchlistapi.TorrentFileStatus{
				Id: file.ID, Path: file.Path, Length: file.Length,
			}
		}
		fileStats = &files
	}
	bytesCompleted := status.BytesCompleted
	bytesMissing := status.BytesMissing
	activePeers := status.ActivePeers
	totalPeers := status.TotalPeers
	readers := status.Readers
	return watchlistapi.TorrentStatus{
		Hash: status.Hash, Name: name, Title: title,
		TorrentSize: status.TorrentSize, FileStats: fileStats,
		BytesCompleted: &bytesCompleted, BytesMissing: &bytesMissing,
		ActivePeers: &activePeers, TotalPeers: &totalPeers, Readers: &readers,
	}
}

func apiTorrentStatusList(statuses []streaming.TorrentStatus) watchlistapi.TorrentStatusList {
	torrents := make([]watchlistapi.TorrentStatus, len(statuses))
	for i, status := range statuses {
		torrents[i] = ApiTorrentStatus(status)
	}
	return watchlistapi.TorrentStatusList{Torrents: torrents}
}

func ApiTorrentSearchResponse(search streaming.TorrentSearchResponse) watchlistapi.TorrentSearchResponse {
	results := make([]watchlistapi.TorrentSearchResult, len(search.Results))
	for i, result := range search.Results {
		results[i] = watchlistapi.TorrentSearchResult{
			Name: result.Name, SizeBytes: result.SizeBytes,
			Seeders: result.Seeders, Leechers: result.Leechers,
			Source: result.Source, Engine: watchlistapi.TorrentSearchResultEngine(result.Engine),
		}
		if result.PageURL != "" {
			results[i].PageUrl = &result.PageURL
		}
	}
	warnings := search.Warnings
	if warnings == nil {
		warnings = []string{}
	}
	return watchlistapi.TorrentSearchResponse{Results: results, Warnings: warnings}
}
