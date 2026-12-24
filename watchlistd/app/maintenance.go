// Maintenance actions, the local-intent guard and browser-origin rejection.

package app

import (
	"context"
	"errors"
	"log/slog"
	"net/http"
	"strings"
	"time"

	catalogue "github.com/actions-bot-builder/dotfiles/watchlistd/catalogue"
	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	history "github.com/actions-bot-builder/dotfiles/watchlistd/media/history"
	storage "github.com/actions-bot-builder/dotfiles/watchlistd/storage"
	watchorder "github.com/actions-bot-builder/dotfiles/watchlistd/watchorder"
)

// These daemon controls are for native clients, not web pages. Check the
// Origin on the actual request, not just the CORS preflight.
func localIntent(next http.HandlerFunc) http.HandlerFunc {
	return func(w http.ResponseWriter, r *http.Request) {
		if r.Header.Get("Origin") != "" {
			rejectBrowserOrigin(w)
			return
		}
		next(w, r)
	}
}

func rejectBrowserOrigin(w http.ResponseWriter) {
	core.WriteAPIError(w, http.StatusForbidden, core.ApiErrorLocalIntent, "this action requires a native client")
}

const maintenancePathPrefix = "/api/maintenance/"

type MaintenanceAction string

const (
	MaintenanceActionCalendar MaintenanceAction = "calendar"
	maintenanceActionTVMaze   MaintenanceAction = "tvmaze"
	maintenanceActionAnime    MaintenanceAction = "anime"
	MaintenanceActionSnapshot MaintenanceAction = "snapshot"
	maintenanceActionHistory  MaintenanceAction = "history"
	maintenanceActionRelated  MaintenanceAction = "related"
)

type maintenanceActionHandler struct {
	masterOnly bool
	timeout    time.Duration
	run        func(*Daemon, context.Context) error
}

var MaintenanceActionHandlers = map[MaintenanceAction]maintenanceActionHandler{
	MaintenanceActionCalendar: {
		run: func(p *Daemon, ctx context.Context) error {
			return catalogue.SyncCalendar(ctx, p.cfg.DotfilesWatcher.RepoPath, true)
		},
	},
	maintenanceActionTVMaze: {
		masterOnly: true,
		run: func(p *Daemon, ctx context.Context) error {
			force := true
			_, failures := catalogue.CheckAllShowsReport(ctx, p.cfg.DotfilesWatcher.RepoPath, core.TriggerUpdatesPayload{Force: &force})
			return errors.Join(failures...)
		},
	},
	maintenanceActionAnime: {
		masterOnly: true,
		run: func(_ *Daemon, ctx context.Context) error {
			_, failures := watchorder.CheckAllAnimeWatchOrdersReportErrors(ctx, core.GetBaseDir(), true)
			return errors.Join(failures...)
		},
	},
	MaintenanceActionSnapshot: {
		masterOnly: true,
		run: func(_ *Daemon, ctx context.Context) error {
			_, err := storage.GenerateConfiguredSnapshot(ctx)
			return err
		},
	},
	maintenanceActionHistory: {
		run: func(_ *Daemon, ctx context.Context) error {
			_, err := history.ExportLocalWatchHistory(ctx, core.GetBaseDir(), "", true)
			return err
		},
	},
	maintenanceActionRelated: {
		timeout: 2 * time.Hour,
		run: func(p *Daemon, ctx context.Context) error {
			if p.Related == nil {
				return errors.New("related titles client is not configured")
			}
			_, failures := p.refreshRelatedTitles(ctx, true)
			return errors.Join(failures...)
		},
	},
}

// The generated router validates the contract, not intent: its maintenance
// route carries the same Origin rule as localIntent.
func localIntentMiddleware(next http.Handler) http.Handler {
	return http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		if strings.HasPrefix(r.URL.Path, maintenancePathPrefix) && r.Header.Get("Origin") != "" {
			rejectBrowserOrigin(w)
			return
		}
		next.ServeHTTP(w, r)
	})
}

// runMaintenance queues one action and returns the status its route answers
// with. The names mirror the enum the router enforces.
func (p *Daemon) RunMaintenance(ctx context.Context, action MaintenanceAction) (status int, code core.ApiErrorCode, message string) {
	handler, ok := MaintenanceActionHandlers[action]
	if !ok {
		return http.StatusBadRequest, core.ApiErrorUnknownMaintenanceAction, "unknown maintenance action"
	}
	if handler.masterOnly && !p.IsMaster.Load() {
		return http.StatusConflict, core.ApiErrorNotMaster, "run this action on the elected watchlist master"
	}
	if _, running := p.actions.LoadOrStore(string(action), struct{}{}); running {
		return http.StatusConflict, core.ApiErrorActionRunning, "this action is already running"
	}
	if !core.StartWatchlistBackgroundJob() {
		p.actions.Delete(string(action))
		return http.StatusServiceUnavailable, core.ApiErrorShuttingDown, "watchlistd is shutting down"
	}
	// The daemon's context, not the request's: the reply returns at once.
	go func() {
		defer core.FinishWatchlistBackgroundJob()
		defer p.actions.Delete(string(action))
		timeout := handler.timeout
		if timeout == 0 {
			timeout = 5 * time.Minute
		}
		jobCtx, cancel := context.WithTimeout(ctx, timeout)
		defer cancel()
		if handler.masterOnly {
			jobCtx = p.MasterPublicationContext(jobCtx)
		}
		if err := handler.run(p, jobCtx); err != nil && !errors.Is(err, core.ErrCalendarPublishDeferred) && jobCtx.Err() == nil {
			slog.Warn("Watchlist: manual maintenance failed", "action", action, "error", err)
		}
		CleanupMemory()
	}()
	return http.StatusAccepted, "", ""
}

// jobContext keeps a pass alive after the client goes away; the daemon context
// still cancels it on shutdown.
func (server *WatchlistServer) jobContext(timeout time.Duration) (context.Context, context.CancelFunc) {
	base := server.DaemonCtx
	if base == nil {
		base = context.Background()
	}
	return context.WithTimeout(base, timeout)
}

func (p *Daemon) dotfilesSynced(w http.ResponseWriter, _ *http.Request) {
	storage.RefreshEventStoreFromDisk()
	catalogue.ScheduleCalendarSync(p.cfg.DotfilesWatcher.RepoPath)
	w.WriteHeader(http.StatusNoContent)
}
