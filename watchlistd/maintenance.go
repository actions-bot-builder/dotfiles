// Maintenance actions, the local-intent guard and browser-origin rejection.

package watchlist

import (
	"context"
	"errors"
	"log/slog"
	"net/http"
	"strings"
	"time"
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
	writeAPIError(w, http.StatusForbidden, apiErrorLocalIntent, "this action requires a native client")
}

const maintenancePathPrefix = "/api/maintenance/"

type maintenanceAction string

const (
	maintenanceActionCalendar maintenanceAction = "calendar"
	maintenanceActionTVMaze   maintenanceAction = "tvmaze"
	maintenanceActionAnime    maintenanceAction = "anime"
	maintenanceActionSnapshot maintenanceAction = "snapshot"
	maintenanceActionHistory  maintenanceAction = "history"
	maintenanceActionRelated  maintenanceAction = "related"
)

type maintenanceActionHandler struct {
	masterOnly bool
	timeout    time.Duration
	run        func(*Daemon, context.Context) error
}

var maintenanceActionHandlers = map[maintenanceAction]maintenanceActionHandler{
	maintenanceActionCalendar: {
		run: func(p *Daemon, ctx context.Context) error {
			return SyncCalendar(ctx, p.cfg.DotfilesWatcher.RepoPath, true)
		},
	},
	maintenanceActionTVMaze: {
		masterOnly: true,
		run: func(p *Daemon, ctx context.Context) error {
			force := true
			_, failures := CheckAllShowsReport(ctx, p.cfg.DotfilesWatcher.RepoPath, TriggerUpdatesPayload{Force: &force})
			return errors.Join(failures...)
		},
	},
	maintenanceActionAnime: {
		masterOnly: true,
		run: func(_ *Daemon, ctx context.Context) error {
			_, failures := CheckAllAnimeWatchOrdersReportErrors(ctx, getBaseDir(), true)
			return errors.Join(failures...)
		},
	},
	maintenanceActionSnapshot: {
		masterOnly: true,
		run: func(_ *Daemon, ctx context.Context) error {
			_, err := generateConfiguredSnapshot(ctx)
			return err
		},
	},
	maintenanceActionHistory: {
		run: func(_ *Daemon, ctx context.Context) error {
			_, err := ExportLocalWatchHistory(ctx, getBaseDir(), "", true)
			return err
		},
	},
	maintenanceActionRelated: {
		timeout: 2 * time.Hour,
		run: func(p *Daemon, ctx context.Context) error {
			if p.related == nil {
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
func (p *Daemon) runMaintenance(ctx context.Context, action maintenanceAction) (status int, code apiErrorCode, message string) {
	handler, ok := maintenanceActionHandlers[action]
	if !ok {
		return http.StatusBadRequest, apiErrorUnknownMaintenanceAction, "unknown maintenance action"
	}
	if handler.masterOnly && !p.isMaster.Load() {
		return http.StatusConflict, apiErrorNotMaster, "run this action on the elected watchlist master"
	}
	if _, running := p.actions.LoadOrStore(string(action), struct{}{}); running {
		return http.StatusConflict, apiErrorActionRunning, "this action is already running"
	}
	if !startWatchlistBackgroundJob() {
		p.actions.Delete(string(action))
		return http.StatusServiceUnavailable, apiErrorShuttingDown, "watchlistd is shutting down"
	}
	// The daemon's context, not the request's: the reply returns at once.
	go func() {
		defer finishWatchlistBackgroundJob()
		defer p.actions.Delete(string(action))
		timeout := handler.timeout
		if timeout == 0 {
			timeout = 5 * time.Minute
		}
		jobCtx, cancel := context.WithTimeout(ctx, timeout)
		defer cancel()
		if handler.masterOnly {
			jobCtx = p.masterPublicationContext(jobCtx)
		}
		if err := handler.run(p, jobCtx); err != nil && !errors.Is(err, ErrCalendarPublishDeferred) && jobCtx.Err() == nil {
			slog.Warn("Watchlist: manual maintenance failed", "action", action, "error", err)
		}
		CleanupMemory()
	}()
	return http.StatusAccepted, "", ""
}

// jobContext keeps a pass alive after the client goes away; the daemon context
// still cancels it on shutdown.
func (server *watchlistServer) jobContext(timeout time.Duration) (context.Context, context.CancelFunc) {
	base := server.daemonCtx
	if base == nil {
		base = context.Background()
	}
	return context.WithTimeout(base, timeout)
}

func (p *Daemon) dotfilesSynced(w http.ResponseWriter, _ *http.Request) {
	RefreshEventStoreFromDisk()
	ScheduleCalendarSync(p.cfg.DotfilesWatcher.RepoPath)
	w.WriteHeader(http.StatusNoContent)
}
