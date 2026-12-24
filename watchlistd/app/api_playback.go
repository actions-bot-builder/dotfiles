// Playback report endpoint.

package app

import (
	"context"
	"strings"

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	playback "github.com/actions-bot-builder/dotfiles/watchlistd/media/playback"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
	"github.com/samber/lo"
)

func (server *WatchlistServer) RecordPlayback(ctx context.Context, request watchlistapi.RecordPlaybackRequestObject) (watchlistapi.RecordPlaybackResponseObject, error) {
	if request.Body == nil || strings.TrimSpace(request.Body.Path) == "" {
		return watchlistapi.RecordPlayback400JSONResponse{BadRequestJSONResponse: core.NewBadRequest(core.ApiErrorInvalidPlaybackReport, "path is required")}, nil
	}
	report := playback.PlaybackReport{
		Path:          request.Body.Path,
		Position:      request.Body.Position,
		Duration:      lo.FromPtr(request.Body.Duration),
		ItemID:        lo.FromPtr(request.Body.ItemId),
		PlayedAt:      lo.FromPtr(request.Body.PlayedAt),
		TorrentSource: lo.FromPtr(request.Body.TorrentSource),
		TorrentFile:   lo.FromPtr(request.Body.TorrentFile),
	}
	if request.Body.Event != nil {
		report.Event = playback.PlaybackEvent(*request.Body.Event)
	}
	items, err := playback.RecordPlaybackReport(ctx, core.GetBaseDir(), report)
	if err != nil {
		return watchlistapi.RecordPlayback500JSONResponse{ServerErrorJSONResponse: core.NewServerError(core.ApiErrorPlaybackSaveFailed, err.Error())}, nil
	}
	if items == nil {
		items = []string{}
	}
	return watchlistapi.RecordPlayback200JSONResponse{Items: items}, nil
}
