// HTTP server state and the endpoints that are not resource-specific: version, health, revision, custom order, maintenance.

package app

import (
	"context"
	"crypto/sha256"
	"errors"
	"fmt"
	"net/http"
	"os"
	"strings"
	"sync"

	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray"
	catalogue "github.com/actions-bot-builder/dotfiles/watchlistd/catalogue"
	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	lanpkg "github.com/actions-bot-builder/dotfiles/watchlistd/media/lan"
	"github.com/actions-bot-builder/dotfiles/watchlistd/protection"
	seriesgraph "github.com/actions-bot-builder/dotfiles/watchlistd/seriesgraph"
	storage "github.com/actions-bot-builder/dotfiles/watchlistd/storage"
	streaming "github.com/actions-bot-builder/dotfiles/watchlistd/streaming"
	related "github.com/actions-bot-builder/dotfiles/watchlistd/watchlist/related"
	watchorder "github.com/actions-bot-builder/dotfiles/watchlistd/watchorder"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
	"github.com/actions-bot-builder/dotfiles/watchlistd/internal/config"
	"github.com/actions-bot-builder/dotfiles/watchlistd/internal/version"
	"github.com/samber/lo"
)

type WatchlistServer struct {
	DaemonCtx     context.Context
	Cfg           *config.Settings
	RepoPath      string
	Lan           *lanpkg.LANService
	Health        *core.BackgroundHealth
	ItemRatings   *catalogue.ItemRatingsCache
	Torrents      *streaming.TorrentService
	TorrentSearch *streaming.TorrentSearchService
	Protection    *protection.Manager
	// Injected by serve(): the election flags and action registry are daemon state.
	Maintenance func(action MaintenanceAction) (status int, code core.ApiErrorCode, message string)

	// Built once per server: the client owns the Twitch OAuth token cache.
	IgdbOnce   sync.Once
	IgdbClient *catalogue.IGDBClient

	AnilistOnce   sync.Once
	AnilistClient *watchorder.AniListClient

	OpenLibraryOnce   sync.Once
	OpenLibraryClient *catalogue.OpenLibraryClient

	SeriesGraphOnce   sync.Once
	SeriesGraphClient *seriesgraph.SeriesGraphClient

	ImdbOnce   sync.Once
	ImdbClient *catalogue.ImdbClient

	WikidataOnce   sync.Once
	WikidataClient *catalogue.WikidataClient

	// Built once per server: the dialog asks the same handful of titles every
	// time it opens, and OMDb's quota is shared with synopses.
	RelatedRatingsOnce  sync.Once
	RelatedRatingsCache *related.ImdbRatingsCache

	// Item ids whose metadata pass is in flight, so a duplicate click is a no-op.
	RefreshingItems sync.Map
}

func (server *WatchlistServer) relatedRatings() *related.ImdbRatingsCache {
	server.RelatedRatingsOnce.Do(func() {
		server.RelatedRatingsCache = related.NewIMDbRatingsCacheAt(related.RelatedRatingsPath())
	})
	return server.RelatedRatingsCache
}

func NewWatchlistServer(daemonCtx context.Context, cfg *config.Settings, itemRatings *catalogue.ItemRatingsCache) *WatchlistServer {
	return &WatchlistServer{
		DaemonCtx:   daemonCtx,
		Cfg:         cfg,
		RepoPath:    omnitray.ExpandPath(cfg.DotfilesWatcher.RepoPath),
		ItemRatings: itemRatings,
	}
}

func (server *WatchlistServer) gamesClient() *catalogue.IGDBClient {
	server.IgdbOnce.Do(func() {
		server.IgdbClient = catalogue.NewIGDBClient(server.Cfg.TwitchNotifier.ClientID, server.Cfg.TwitchNotifier.ClientSecret)
	})
	return server.IgdbClient
}

func (server *WatchlistServer) anilist() *watchorder.AniListClient {
	server.AnilistOnce.Do(func() {
		server.AnilistClient = watchorder.NewAniListClient("", nil)
	})
	return server.AnilistClient
}

// Version omits ContractRevision for unstamped builds: a client must not trust a
// revision the binary was never built for.
func (server *WatchlistServer) Version(_ context.Context, _ watchlistapi.VersionRequestObject) (watchlistapi.VersionResponseObject, error) {
	info := watchlistapi.VersionInfo{Version: version.GitCommit}
	if revision := strings.TrimSpace(version.ContractRevision); version.IsStampedRevision(revision) {
		info.ContractRevision = &revision
	}
	return watchlistapi.Version200JSONResponse(info), nil
}

func (server *WatchlistServer) Ping(_ context.Context, _ watchlistapi.PingRequestObject) (watchlistapi.PingResponseObject, error) {
	return watchlistapi.Ping200JSONResponse{Status: string(core.BackgroundStatusOK)}, nil
}

// SubscribeEvents is served by the HTTP adapter because SSE needs the raw
// ResponseWriter. This stub only satisfies the strict interface.
func (server *WatchlistServer) SubscribeEvents(_ context.Context, _ watchlistapi.SubscribeEventsRequestObject) (watchlistapi.SubscribeEventsResponseObject, error) {
	return nil, errors.New("SSE streams are served by the HTTP adapter, not the strict handler")
}

func (server *WatchlistServer) GetHealth(ctx context.Context, _ watchlistapi.GetHealthRequestObject) (watchlistapi.GetHealthResponseObject, error) {
	store := core.CurrentEventStore()
	if store == nil {
		return watchlistapi.GetHealth503JSONResponse{ServiceUnavailableJSONResponse: core.NewServiceUnavailable(core.ApiErrorWatchlistUnavailable, "event store is not configured")}, nil
	}
	if _, err := store.Revision(ctx); err != nil {
		return watchlistapi.GetHealth503JSONResponse{ServiceUnavailableJSONResponse: core.NewServiceUnavailable(core.ApiErrorWatchlistUnavailable, err.Error())}, nil
	}
	response := watchlistapi.HealthInfo{Status: string(core.BackgroundStatusOK)}
	skipped := int64(store.SkippedEventCount())
	response.SkippedEvents = &skipped
	jobs := make([]watchlistapi.HealthJob, 0, len(core.BackgroundJobs))
	if server.Health != nil {
		for _, job := range server.Health.Snapshot() {
			converted := watchlistapi.HealthJob{
				Name:         string(job.Name),
				Status:       string(job.Status),
				Message:      lo.EmptyableToPtr(job.Message),
				FailingSince: job.FailingSince,
			}
			if job.ConsecutiveFailures > 0 {
				converted.ConsecutiveFailures = lo.ToPtr(int64(job.ConsecutiveFailures))
			}
			if job.Status != core.BackgroundStatusOK {
				response.Status = string(core.BackgroundStatusDegraded)
			}
			jobs = append(jobs, converted)
		}
	}
	response.Jobs = &jobs
	return watchlistapi.GetHealth200JSONResponse(response), nil
}

// decorateWatchlistRevision adds the sources the event journal cannot see (peer
// availability, watch_orders.json and library_state.json), so every publisher
// compares like with like. It hashes those files byte for byte, so their writers
// encode deterministically.
func DecorateWatchlistRevision(baseDir, revision string) string {
	revision = lanpkg.RemoteAvailability(baseDir).Revision(revision)
	if data, err := os.ReadFile(watchorder.WatchOrdersFilePath(baseDir)); err == nil {
		digest := sha256.Sum256(data)
		revision = fmt.Sprintf("%s:%x", revision, digest[:8])
	}
	if data, err := os.ReadFile(storage.LocalStatePath(baseDir)); err == nil {
		digest := sha256.Sum256(data)
		revision = fmt.Sprintf("%s:%x", revision, digest[:8])
	}
	return revision
}

func broadcastWatchlistChange() {
	core.GlobalHub.Broadcast()
}

func (server *WatchlistServer) GetRevision(_ context.Context, _ watchlistapi.GetRevisionRequestObject) (watchlistapi.GetRevisionResponseObject, error) {
	revision, err := storage.GetRevision()
	if err != nil {
		return watchlistapi.GetRevision500JSONResponse{ServerErrorJSONResponse: core.NewServerError(core.ApiErrorRevisionUnavailable, err.Error())}, nil
	}
	return watchlistapi.GetRevision200JSONResponse{Revision: DecorateWatchlistRevision(core.GetBaseDir(), revision)}, nil
}

func (server *WatchlistServer) GetCustomOrder(_ context.Context, _ watchlistapi.GetCustomOrderRequestObject) (watchlistapi.GetCustomOrderResponseObject, error) {
	order, err := storage.LoadCustomOrder()
	if err != nil {
		return watchlistapi.GetCustomOrder500JSONResponse{ServerErrorJSONResponse: core.NewServerError(core.ApiErrorCustomOrderUnavailable, err.Error())}, nil
	}
	// The contract declares an array, so never return JSON null.
	if order == nil {
		order = []string{}
	}
	return watchlistapi.GetCustomOrder200JSONResponse(order), nil
}

func (server *WatchlistServer) SetCustomOrder(_ context.Context, request watchlistapi.SetCustomOrderRequestObject) (watchlistapi.SetCustomOrderResponseObject, error) {
	if request.Body == nil {
		return watchlistapi.SetCustomOrder400JSONResponse{BadRequestJSONResponse: core.NewBadRequest(core.ApiErrorInvalidCustomOrder, core.MsgRequestBodyRequired)}, nil
	}
	if err := storage.SetCustomOrder(*request.Body); err != nil {
		return watchlistapi.SetCustomOrder500JSONResponse{ServerErrorJSONResponse: core.NewServerError(core.ApiErrorCustomOrderSaveFailed, err.Error())}, nil
	}
	return watchlistapi.SetCustomOrder200Response{}, nil
}

// parseRequestID cleans a path id and returns the 400 body when it is empty.
// Handlers embed the body themselves: every generated operation declares its own
// response type, so a shared helper would only move the type switch inward.
func parseRequestID(id watchlistapi.MediaId) (string, *watchlistapi.BadRequestJSONResponse) {
	cid := core.CleanID(id)
	if cid == "" {
		resp := core.NewBadRequest(core.ApiErrorInvalidMediaID, core.MsgIDRequired)
		return "", &resp
	}
	return cid, nil
}

func (server *WatchlistServer) RunMaintenance(_ context.Context, request watchlistapi.RunMaintenanceRequestObject) (watchlistapi.RunMaintenanceResponseObject, error) {
	if server.Maintenance == nil {
		return watchlistapi.RunMaintenance503JSONResponse{ServiceUnavailableJSONResponse: core.NewServiceUnavailable(core.ApiErrorMaintenanceUnavailable, "the daemon controls are not running")}, nil
	}
	status, code, message := server.Maintenance(MaintenanceAction(request.Action))
	switch status {
	case http.StatusAccepted:
		return watchlistapi.RunMaintenance202JSONResponse{Status: watchlistapi.Accepted}, nil
	case http.StatusBadRequest:
		return watchlistapi.RunMaintenance400JSONResponse{BadRequestJSONResponse: core.NewBadRequest(code, message)}, nil
	case http.StatusForbidden:
		return watchlistapi.RunMaintenance403JSONResponse{ForbiddenJSONResponse: core.NewForbidden(code, message)}, nil
	case http.StatusConflict:
		return watchlistapi.RunMaintenance409JSONResponse{ConflictJSONResponse: core.NewConflict(code, message)}, nil
	}
	return watchlistapi.RunMaintenance503JSONResponse{ServiceUnavailableJSONResponse: core.NewServiceUnavailable(code, message)}, nil
}
