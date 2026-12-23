// Playback report endpoint.

package watchlist

import (
	"context"
	"strings"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
	"github.com/samber/lo"
)

func (server *watchlistServer) RecordPlayback(ctx context.Context, request watchlistapi.RecordPlaybackRequestObject) (watchlistapi.RecordPlaybackResponseObject, error) {
	if request.Body == nil || strings.TrimSpace(request.Body.Path) == "" {
		return watchlistapi.RecordPlayback400JSONResponse{BadRequestJSONResponse: newBadRequest(apiErrorInvalidPlaybackReport, "path is required")}, nil
	}
	report := PlaybackReport{
		Path:          request.Body.Path,
		Position:      request.Body.Position,
		Duration:      lo.FromPtr(request.Body.Duration),
		ItemID:        lo.FromPtr(request.Body.ItemId),
		PlayedAt:      lo.FromPtr(request.Body.PlayedAt),
		TorrentSource: lo.FromPtr(request.Body.TorrentSource),
		TorrentFile:   lo.FromPtr(request.Body.TorrentFile),
	}
	if request.Body.Event != nil {
		report.Event = playbackEvent(*request.Body.Event)
	}
	items, err := RecordPlaybackReport(ctx, getBaseDir(), report)
	if err != nil {
		return watchlistapi.RecordPlayback500JSONResponse{ServerErrorJSONResponse: newServerError(apiErrorPlaybackSaveFailed, err.Error())}, nil
	}
	if items == nil {
		items = []string{}
	}
	return watchlistapi.RecordPlayback200JSONResponse{Items: items}, nil
}
