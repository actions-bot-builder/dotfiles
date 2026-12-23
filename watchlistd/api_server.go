// HTTP server state and the endpoints that are not resource-specific: version, health, revision, custom order, maintenance.

package watchlist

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
	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
	"github.com/actions-bot-builder/dotfiles/watchlistd/internal/config"
	"github.com/actions-bot-builder/dotfiles/watchlistd/internal/version"
	"github.com/samber/lo"
)

type watchlistServer struct {
	daemonCtx     context.Context
	cfg           *config.Settings
	repoPath      string
	lan           *LANService
	health        *backgroundHealth
	itemRatings   *itemRatingsCache
	torrents      *torrentService
	torrentSearch *torrentSearchService
	// Injected by serve(): the election flags and action registry are daemon state.
	maintenance func(action maintenanceAction) (status int, code apiErrorCode, message string)

	// Built once per server: the client owns the Twitch OAuth token cache.
	igdbOnce   sync.Once
	igdbClient *IGDBClient

	anilistOnce   sync.Once
	anilistClient *AniListClient

	openLibraryOnce   sync.Once
	openLibraryClient *openLibraryClient

	seriesGraphOnce   sync.Once
	seriesGraphClient *seriesGraphClient

	imdbOnce   sync.Once
	imdbClient *imdbClient

	wikidataOnce   sync.Once
	wikidataClient *wikidataClient

	// Built once per server: the dialog asks the same handful of titles every
	// time it opens, and OMDb's quota is shared with synopses.
	relatedRatingsOnce  sync.Once
	relatedRatingsCache *imdbRatingsCache

	// Item ids whose metadata pass is in flight, so a duplicate click is a no-op.
	refreshingItems sync.Map
}

func (server *watchlistServer) relatedRatings() *imdbRatingsCache {
	server.relatedRatingsOnce.Do(func() {
		server.relatedRatingsCache = newIMDbRatingsCacheAt(relatedRatingsPath())
	})
	return server.relatedRatingsCache
}

func newWatchlistServer(daemonCtx context.Context, cfg *config.Settings, itemRatings *itemRatingsCache) *watchlistServer {
	return &watchlistServer{
		daemonCtx:   daemonCtx,
		cfg:         cfg,
		repoPath:    omnitray.ExpandPath(cfg.DotfilesWatcher.RepoPath),
		itemRatings: itemRatings,
	}
}

func (server *watchlistServer) gamesClient() *IGDBClient {
	server.igdbOnce.Do(func() {
		server.igdbClient = NewIGDBClient(server.cfg.TwitchNotifier.ClientID, server.cfg.TwitchNotifier.ClientSecret)
	})
	return server.igdbClient
}

func (server *watchlistServer) anilist() *AniListClient {
	server.anilistOnce.Do(func() {
		server.anilistClient = NewAniListClient("", nil)
	})
	return server.anilistClient
}

// Version omits ContractRevision for unstamped builds: a client must not trust a
// revision the binary was never built for.
func (server *watchlistServer) Version(_ context.Context, _ watchlistapi.VersionRequestObject) (watchlistapi.VersionResponseObject, error) {
	info := watchlistapi.VersionInfo{Version: version.GitCommit}
	if revision := strings.TrimSpace(version.ContractRevision); version.IsStampedRevision(revision) {
		info.ContractRevision = &revision
	}
	return watchlistapi.Version200JSONResponse(info), nil
}

func (server *watchlistServer) Ping(_ context.Context, _ watchlistapi.PingRequestObject) (watchlistapi.PingResponseObject, error) {
	return watchlistapi.Ping200JSONResponse{Status: string(backgroundStatusOK)}, nil
}

// SubscribeEvents is served by the HTTP adapter because SSE needs the raw
// ResponseWriter. This stub only satisfies the strict interface.
func (server *watchlistServer) SubscribeEvents(_ context.Context, _ watchlistapi.SubscribeEventsRequestObject) (watchlistapi.SubscribeEventsResponseObject, error) {
	return nil, errors.New("SSE streams are served by the HTTP adapter, not the strict handler")
}

func (server *watchlistServer) GetHealth(ctx context.Context, _ watchlistapi.GetHealthRequestObject) (watchlistapi.GetHealthResponseObject, error) {
	store := currentEventStore()
	if store == nil {
		return watchlistapi.GetHealth503JSONResponse{ServiceUnavailableJSONResponse: newServiceUnavailable(apiErrorWatchlistUnavailable, "event store is not configured")}, nil
	}
	if _, err := store.Revision(ctx); err != nil {
		return watchlistapi.GetHealth503JSONResponse{ServiceUnavailableJSONResponse: newServiceUnavailable(apiErrorWatchlistUnavailable, err.Error())}, nil
	}
	response := watchlistapi.HealthInfo{Status: string(backgroundStatusOK)}
	skipped := int64(store.SkippedEventCount())
	response.SkippedEvents = &skipped
	jobs := make([]watchlistapi.HealthJob, 0, len(backgroundJobs))
	if server.health != nil {
		for _, job := range server.health.snapshot() {
			converted := watchlistapi.HealthJob{
				Name:         string(job.Name),
				Status:       string(job.Status),
				Message:      lo.EmptyableToPtr(job.Message),
				FailingSince: job.FailingSince,
			}
			if job.ConsecutiveFailures > 0 {
				converted.ConsecutiveFailures = lo.ToPtr(int64(job.ConsecutiveFailures))
			}
			if job.Status != backgroundStatusOK {
				response.Status = string(backgroundStatusDegraded)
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
func decorateWatchlistRevision(baseDir, revision string) string {
	revision = remoteAvailability(baseDir).revision(revision)
	if data, err := os.ReadFile(watchOrdersFilePath(baseDir)); err == nil {
		digest := sha256.Sum256(data)
		revision = fmt.Sprintf("%s:%x", revision, digest[:8])
	}
	if data, err := os.ReadFile(localStatePath(baseDir)); err == nil {
		digest := sha256.Sum256(data)
		revision = fmt.Sprintf("%s:%x", revision, digest[:8])
	}
	return revision
}

func broadcastWatchlistChange() {
	GlobalHub.Broadcast()
}

func (server *watchlistServer) GetRevision(_ context.Context, _ watchlistapi.GetRevisionRequestObject) (watchlistapi.GetRevisionResponseObject, error) {
	revision, err := GetRevision()
	if err != nil {
		return watchlistapi.GetRevision500JSONResponse{ServerErrorJSONResponse: newServerError(apiErrorRevisionUnavailable, err.Error())}, nil
	}
	return watchlistapi.GetRevision200JSONResponse{Revision: decorateWatchlistRevision(getBaseDir(), revision)}, nil
}

func (server *watchlistServer) GetCustomOrder(_ context.Context, _ watchlistapi.GetCustomOrderRequestObject) (watchlistapi.GetCustomOrderResponseObject, error) {
	order, err := LoadCustomOrder()
	if err != nil {
		return watchlistapi.GetCustomOrder500JSONResponse{ServerErrorJSONResponse: newServerError(apiErrorCustomOrderUnavailable, err.Error())}, nil
	}
	// The contract declares an array, so never return JSON null.
	if order == nil {
		order = []string{}
	}
	return watchlistapi.GetCustomOrder200JSONResponse(order), nil
}

func (server *watchlistServer) SetCustomOrder(_ context.Context, request watchlistapi.SetCustomOrderRequestObject) (watchlistapi.SetCustomOrderResponseObject, error) {
	if request.Body == nil {
		return watchlistapi.SetCustomOrder400JSONResponse{BadRequestJSONResponse: newBadRequest(apiErrorInvalidCustomOrder, msgRequestBodyRequired)}, nil
	}
	if err := SetCustomOrder(*request.Body); err != nil {
		return watchlistapi.SetCustomOrder500JSONResponse{ServerErrorJSONResponse: newServerError(apiErrorCustomOrderSaveFailed, err.Error())}, nil
	}
	return watchlistapi.SetCustomOrder200Response{}, nil
}

// parseRequestID cleans a path id and returns the 400 body when it is empty.
// Handlers embed the body themselves: every generated operation declares its own
// response type, so a shared helper would only move the type switch inward.
func parseRequestID(id watchlistapi.MediaId) (string, *watchlistapi.BadRequestJSONResponse) {
	cid := cleanID(id)
	if cid == "" {
		resp := newBadRequest(apiErrorInvalidMediaID, msgIDRequired)
		return "", &resp
	}
	return cid, nil
}

func (server *watchlistServer) RunMaintenance(_ context.Context, request watchlistapi.RunMaintenanceRequestObject) (watchlistapi.RunMaintenanceResponseObject, error) {
	if server.maintenance == nil {
		return watchlistapi.RunMaintenance503JSONResponse{ServiceUnavailableJSONResponse: newServiceUnavailable(apiErrorMaintenanceUnavailable, "the daemon controls are not running")}, nil
	}
	status, code, message := server.maintenance(maintenanceAction(request.Action))
	switch status {
	case http.StatusAccepted:
		return watchlistapi.RunMaintenance202JSONResponse{Status: watchlistapi.Accepted}, nil
	case http.StatusBadRequest:
		return watchlistapi.RunMaintenance400JSONResponse{BadRequestJSONResponse: newBadRequest(code, message)}, nil
	case http.StatusForbidden:
		return watchlistapi.RunMaintenance403JSONResponse{ForbiddenJSONResponse: newForbidden(code, message)}, nil
	case http.StatusConflict:
		return watchlistapi.RunMaintenance409JSONResponse{ConflictJSONResponse: newConflict(code, message)}, nil
	}
	return watchlistapi.RunMaintenance503JSONResponse{ServiceUnavailableJSONResponse: newServiceUnavailable(code, message)}, nil
}
