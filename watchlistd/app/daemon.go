// Process lifecycle: HTTP listener, leader election, background jobs, shutdown.

package app

import (
	"context"
	"errors"
	"fmt"
	"log/slog"
	"math/rand"
	"net"
	"net/http"
	"os"
	"path/filepath"
	"strconv"
	"sync"
	"sync/atomic"
	"time"

	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray"
	catalogue "github.com/actions-bot-builder/dotfiles/watchlistd/catalogue"
	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	"github.com/actions-bot-builder/dotfiles/watchlistd/internal/config"
	history "github.com/actions-bot-builder/dotfiles/watchlistd/media/history"
	lanpkg "github.com/actions-bot-builder/dotfiles/watchlistd/media/lan"
	"github.com/actions-bot-builder/dotfiles/watchlistd/protection"
	storage "github.com/actions-bot-builder/dotfiles/watchlistd/storage"
	streaming "github.com/actions-bot-builder/dotfiles/watchlistd/streaming"
	relatedpkg "github.com/actions-bot-builder/dotfiles/watchlistd/watchlist/related"
	watchorder "github.com/actions-bot-builder/dotfiles/watchlistd/watchorder"
)

type Daemon struct {
	cfg        *config.Settings
	Mu         core.WatchlistRWMutex
	Status     core.DaemonStatus
	Addr       string
	lan        *lanpkg.LANService
	Protection *protection.Manager
	IsMaster   atomic.Bool
	Health     core.BackgroundHealth
	actions    sync.Map
	// Prevent overlapping passes from fetching the same stale title twice.
	relatedRefreshMu core.WatchlistMutex
	// Built by the API server so the startup pass and the daemon action share
	// the client that serializes Wikidata requests.
	Related *catalogue.WikidataClient
	// Item ratings are local derived data shared by the API and scheduled worker.
	itemRatingsMu core.WatchlistMutex
	ItemRatings   *catalogue.ItemRatingsCache

	// testWrapHandler lets tests observe requests through the real server.
	TestWrapHandler func(http.Handler) http.Handler
}

const (
	defaultWatchlistAddr     = "127.0.0.1:8787"
	WatchlistShutdownTimeout = 5 * time.Second

	// watchHistoryPollInterval is the fallback check cadence when fsnotify is
	// unavailable; the log is rescanned only after its metadata changes.
	watchHistoryPollInterval = time.Minute

	providerCheckCycleInterval = time.Hour
	// Spreads the pass so several machines do not wake on the same tick.
	providerCheckJitterSeconds = 300
	idleMemoryCleanupInterval  = 10 * time.Minute
)

func NewDaemon(cfg *config.Settings) *Daemon {
	return &Daemon{
		cfg:    cfg,
		Status: core.DaemonStatusRunning,
		Addr:   defaultWatchlistAddr,
	}
}

func (p *Daemon) RatingsCache() *catalogue.ItemRatingsCache {
	p.itemRatingsMu.Lock()
	defer p.itemRatingsMu.Unlock()
	if p.ItemRatings == nil {
		p.ItemRatings = catalogue.NewItemRatingsCacheAt(core.GetProviderCheckCachePath(catalogue.ItemRatingsFileName))
	}
	return p.ItemRatings
}

func (p *Daemon) Run(ctx context.Context) error {
	addr := p.Addr
	if addr == "" {
		addr = defaultWatchlistAddr
	}
	listener, err := net.Listen("tcp", addr)
	if err != nil {
		return fmt.Errorf("listen on %s: %w", addr, err)
	}
	defer func() { _ = listener.Close() }()
	return p.Serve(ctx, listener)
}

func (p *Daemon) Serve(ctx context.Context, listener net.Listener) error {
	ctx, cancel := context.WithCancel(ctx)
	defer cancel()

	core.ResetWatchlistBackgroundJobTracking()

	if err := storage.ConfigureEventStoreFromSnapshot(ctx, &p.Health); err != nil {
		return fmt.Errorf("initialize watchlist event storage: %w", err)
	}

	// Protected media folders reconcile independently of the watchlist API and
	// keep running through ordinary daemon restarts via the persistent registry.
	p.Protection = protection.NewManager(protection.Options{TempSuffix: p.cfg.Protection.TempSuffix})
	protectionDone := make(chan struct{})
	go func() {
		defer close(protectionDone)
		p.Protection.Run(ctx)
	}()
	defer func() {
		cancel()
		<-protectionDone
	}()

	// Peer discovery is always on; the media server stays off until another
	// watchlistd host on the LAN asks this one to serve.
	p.lan = lanpkg.NewLANService(core.GetBaseDir())
	lanDone := make(chan struct{})
	go func() {
		defer close(lanDone)
		p.lan.Run(ctx)
	}()
	defer func() {
		cancel()
		p.lan.Stop()
		<-lanDone
	}()

	validatedHandler, api, err := NewWatchlistRouterWithLAN(ctx, p.cfg, p.lan, p.RatingsCache(), &p.Health)
	if err != nil {
		return fmt.Errorf("initialize watchlist API: %w", err)
	}
	api.Protection = p.Protection
	api.Maintenance = func(action MaintenanceAction) (int, core.ApiErrorCode, string) {
		return p.RunMaintenance(ctx, action)
	}
	p.Related = api.wikidata()
	// Torrent streaming shares this process: one bounded in-memory piece cache
	// instead of a second daemon holding whole files. The client is created on
	// the first stream.
	torrents := streaming.NewTorrentService(streaming.TorrentServiceConfig{})
	defer torrents.Close()

	// Torrent search runs in the daemon because it already owns the torrent
	// client and reads the same mymedia config.json for the Jackett settings.
	search := streaming.NewLiveTorrentSearchService(nil, nil)
	api.Torrents = torrents
	api.TorrentSearch = search

	mux := http.NewServeMux()
	torrents.RegisterStreamRoutes(mux)
	protectionHandler := protection.NewHTTPHandler(p.Protection)
	mux.HandleFunc("/api/protection/", localIntent(protectionHandler.ServeHTTP))
	mux.Handle("POST /internal/dotfiles-synced", localIntent(p.dotfilesSynced))
	mux.Handle("/", validatedHandler)
	handler := CorsMiddleware(mux)
	if p.TestWrapHandler != nil {
		handler = p.TestWrapHandler(handler)
	}
	server := &http.Server{
		Handler:           handler,
		ReadHeaderTimeout: 5 * time.Second,
		IdleTimeout:       15 * time.Second,
		MaxHeaderBytes:    1 << 16,
	}

	// Cancel workers and SSE first, then drain requests and background jobs
	// against a single deadline. A listen/serve error must reach systemd.
	serveDone := make(chan error, 1)
	go func() { serveDone <- server.Serve(listener) }()
	slog.Info("Watchlist: API listening on http://" + listener.Addr().String())

	workersDone := make(chan struct{})
	go func() {
		defer close(workersDone)
		p.runWorkers(ctx)
	}()
	var serveErr error
	select {
	case <-ctx.Done():
	case serveErr = <-serveDone:
	}
	cancel()
	deadline := time.Now().Add(WatchlistShutdownTimeout)
	shutdownCtx, stop := context.WithDeadline(context.Background(), deadline)
	defer stop()
	if err := server.Shutdown(shutdownCtx); err != nil {
		slog.Warn("Watchlist: API server shutdown did not complete cleanly", "error", err)
		_ = server.Close()
	}
	if !core.WaitForWatchlistBackgroundJobsUntil(deadline) {
		slog.Warn("Watchlist: background jobs did not finish before shutdown deadline", "timeout", WatchlistShutdownTimeout)
	}
	select {
	case <-workersDone:
	case <-shutdownCtx.Done():
		slog.Warn("Watchlist: workers did not finish before shutdown deadline")
	}
	if errors.Is(serveErr, http.ErrServerClosed) {
		return nil
	}
	return serveErr
}

func (p *Daemon) runWorkers(ctx context.Context) {
	if !omnitray.SleepContext(ctx, 10*time.Second) {
		return
	}
	var workers sync.WaitGroup
	defer workers.Wait()
	workers.Go(func() { p.RunMasterElection(ctx) })

	p.exportLocalAvailability(ctx, "startup")
	p.exportLocalWatchHistory(ctx, "startup")
	workers.Go(func() { p.refreshRelatedTitlesBackground(ctx, false) })
	// The mpv log is an opt-in fallback for players that cannot POST playback;
	// replaying it by default can overwrite newer reported resume positions.
	if history.MpvLogFallbackEnabled() {
		workers.Go(func() {
			history.WatchMpvHistoryLogWithReport(ctx, core.GetBaseDir(), history.GetMpvHistoryPath(), func(err error) {
				p.recordExportResult(ctx, core.JobLocalWatchHistory, "Local watch history export failed", err)
			})
		})
	}
	workers.Go(func() {
		omnitray.Every(ctx, watchHistoryPollInterval, func() {
			p.exportLocalWatchHistory(ctx, "periodic")
		})
	})
	// Warm the local path inventory off the request path: the first /api/items
	// after startup then answers with resolved paths instead of crawling disk.
	workers.Go(func() { lanpkg.LocalPathsFor(core.GetBaseDir()) })
	workers.Go(func() { omnitray.Every(ctx, idleMemoryCleanupInterval, CleanupMemory) })

	for {
		if err := catalogue.SyncCalendar(ctx, p.cfg.DotfilesWatcher.RepoPath, false); err != nil {
			if errors.Is(err, core.ErrCalendarPublishDeferred) {
				slog.Debug("Watchlist: calendar publish deferred until dotfiles sync completes")
			} else {
				slog.Error("Watchlist: background calendar sync failed", "error", err)
			}
		}

		p.exportLocalAvailability(ctx, "periodic")

		CleanupMemory()

		jitter := time.Duration(rand.Intn(providerCheckJitterSeconds)) * time.Second // #nosec G404 -- scheduling jitter, not security-sensitive

		if !omnitray.SleepContext(ctx, jitter) {
			return
		}
		p.RunPeriodicProviderChecks(ctx)

		CleanupMemory()

		if !omnitray.SleepContext(ctx, providerCheckCycleInterval) {
			return
		}
	}
}

func (p *Daemon) exportLocalAvailability(ctx context.Context, phase string) {
	if _, err := lanpkg.ExportLocalAvailability(ctx, core.GetBaseDir(), "", false); err != nil {
		slog.Error("Watchlist: local availability export failed", "phase", phase, "error", err)
		p.recordExportResult(ctx, core.JobLocalAvailability, "Local media availability export failed", err)
		return
	}
	p.Health.Succeed(core.JobLocalAvailability)
}

func (p *Daemon) exportLocalWatchHistory(ctx context.Context, phase string) {
	if _, err := history.ExportLocalWatchHistory(ctx, core.GetBaseDir(), "", false); err != nil {
		slog.Error("Watchlist: local watch history export failed", "phase", phase, "error", err)
		p.recordExportResult(ctx, core.JobLocalWatchHistory, "Local watch history export failed", err)
		return
	}
	p.Health.Succeed(core.JobLocalWatchHistory)
}

func (p *Daemon) recordExportResult(ctx context.Context, job core.BackgroundJob, title string, err error) {
	if err == nil {
		p.Health.Succeed(job)
		return
	}
	core.ReportOperationalIssue(ctx, &p.Health, job, title, err)
}

// runPeriodicProviderChecks is one scheduled pass: calendar, TVMaze, then AniList.
func (p *Daemon) RunPeriodicProviderChecks(ctx context.Context) {
	repoPath := p.cfg.DotfilesWatcher.RepoPath
	healthChanged := false

	if err := catalogue.SyncCalendar(ctx, repoPath, false); err != nil {
		if errors.Is(err, core.ErrCalendarPublishDeferred) {
			// Neither a failure nor a success: leave the state alone.
			slog.Debug("Watchlist: calendar publish deferred until dotfiles sync completes")
		} else {
			slog.Error("Watchlist: background calendar sync failed", "error", err)
			healthChanged = p.Health.Fail(core.JobCalendar, err) || healthChanged
		}
	} else {
		healthChanged = p.Health.Succeed(core.JobCalendar) || healthChanged
	}

	// Refresh per-node sidecars before the master-only provider checks.
	p.refreshRelatedTitlesBackground(ctx, false)

	if !p.IsMaster.Load() {
		slog.Debug("Watchlist: skipping periodic provider checks because this node is not master")
		p.reportBackgroundHealth(healthChanged)
		return
	}

	ctx = p.MasterPublicationContext(ctx)
	updated, showFailures := catalogue.CheckAllShowsReport(ctx, repoPath, core.TriggerUpdatesPayload{})
	if updated > 0 {
		slog.Info("Watchlist: Periodic TVMaze check completed", "updated", updated)
	}
	if len(showFailures) > 0 {
		slog.Warn("Watchlist: periodic TVMaze check had failures",
			"failures", len(showFailures), "first", showFailures[0])
		healthChanged = p.Health.Fail(core.JobTVMaze, ScanFailure(core.JobTVMaze, showFailures)) || healthChanged
	} else {
		healthChanged = p.Health.Succeed(core.JobTVMaze) || healthChanged
	}

	// Scan before the repair pass: a phantom count written by an older build or
	// a provider regression must raise the warning even though the sweep below
	// heals it. The next clean pass clears the warning.
	seasonIssues, seasonErr := watchorder.WatchOrderSeasonCountIssues(core.GetBaseDir())
	switch {
	case seasonErr != nil:
		slog.Error("Watchlist: failed to scan watch order season counts", "error", seasonErr)
		healthChanged = core.ReportOperationalIssue(ctx, &p.Health, core.JobWatchOrderCounts,
			"Anime watch-order counts need attention",
			fmt.Errorf("scan watch order season counts: %w", seasonErr)) || healthChanged
	case len(seasonIssues) > 0:
		slog.Warn("Watchlist: watch order count includes unaired seasons",
			"shows", len(seasonIssues), "first", seasonIssues[0].Error())
		healthChanged = core.ReportOperationalIssue(ctx, &p.Health, core.JobWatchOrderCounts,
			"Anime watch-order counts need attention",
			fmt.Errorf("%d watch order count(s) include unaired seasons: %s",
				len(seasonIssues), seasonIssues[0].Error())) || healthChanged
	default:
		healthChanged = p.Health.Succeed(core.JobWatchOrderCounts) || healthChanged
	}

	animeUpdated, animeFailures := watchorder.CheckAllAnimeWatchOrdersReportErrors(ctx, core.GetBaseDir(), false)
	if animeUpdated > 0 {
		slog.Debug("Watchlist: Periodic Anime Watch Order check completed", "updated", animeUpdated)
	}
	if len(animeFailures) > 0 {
		slog.Warn("Watchlist: periodic anime check had failures",
			"failures", len(animeFailures), "first", animeFailures[0])
		healthChanged = p.Health.Fail(core.JobAniList, ScanFailure(core.JobAniList, animeFailures)) || healthChanged
	} else {
		healthChanged = p.Health.Succeed(core.JobAniList) || healthChanged
	}

	// Stale scores are refetched here, on the provider-check cycle, so opening a
	// details panel never costs a provider lookup.
	if refreshed := p.RatingsCache().RefreshAll(ctx); refreshed > 0 {
		slog.Info("Watchlist: ratings refreshed", "items", refreshed)
	}

	if err := storage.CompactConfiguredStore(ctx, true); err != nil {
		slog.Error("Watchlist: event-store compaction failed", "error", err)
	}

	p.reportBackgroundHealth(healthChanged)
}

func (p *Daemon) refreshRelatedTitles(ctx context.Context, force bool) (int, []error) {
	if p.Related == nil {
		return 0, nil
	}
	p.relatedRefreshMu.Lock()
	defer p.relatedRefreshMu.Unlock()
	return relatedpkg.RefreshRelatedTitles(ctx, core.GetBaseDir(), force, p.Related.FetchRelatedTitles)
}

func (p *Daemon) refreshRelatedTitlesBackground(ctx context.Context, force bool) {
	updated, failures := p.refreshRelatedTitles(ctx, force)
	if len(failures) > 0 {
		slog.Warn("Watchlist: related titles refresh had failures",
			"updated", updated, "failures", len(failures), "first", failures[0], "force", force)
	}
}

// scanFailure folds per-title failures into one error; all-benign passes do not warn.
func ScanFailure(job core.BackgroundJob, failures []error) error {
	var permanent []error
	for _, err := range failures {
		if err == nil || core.IsBenignBackgroundError(err) {
			continue
		}
		permanent = append(permanent, err)
	}
	if len(permanent) == 0 {
		return fmt.Errorf("%w: %s pass only had expected failures", core.ErrProviderTransient, job)
	}
	return fmt.Errorf("%d title(s) failed, first: %w", len(permanent), permanent[0])
}

func (p *Daemon) reportBackgroundHealth(changed bool) {
	if !changed {
		return
	}
	if p.Health.Warning() {
		slog.Warn("Watchlist: background updates are failing",
			"failures", p.Health.Summary())
	} else {
		slog.Info("Watchlist: background updates recovered")
	}
}

func LeaseSyncFailureState(isMaster bool, lastSuccessfulSync, now time.Time, electionCompleted bool) (keepMaster bool, status core.DaemonStatus) {
	if isMaster {
		if now.Sub(lastSuccessfulSync) <= core.LeaseLivenessWindow {
			return true, core.DaemonStatusMasterLeaseSyncPending
		}
		return false, core.DaemonStatusElectionDegraded
	}
	if !electionCompleted {
		return false, core.DaemonStatusElectionPendingLeaseSyncFailed
	}
	return false, ""
}

func (p *Daemon) RunMasterElection(ctx context.Context) {
	if core.CurrentEventStore() == nil {
		p.SetMasterState(false, core.DaemonStatusEventStoreUnavailable)
		slog.Error("Watchlist: cannot elect master without an event store")
		return
	}
	priority := 100
	if configuredPriority, parseErr := strconv.Atoi(os.Getenv("MYTOOLBOX_WATCHLIST_PRIORITY")); parseErr == nil {
		priority = configuredPriority
	}
	var releaseMasterLock func()
	defer func() {
		if releaseMasterLock != nil {
			releaseMasterLock()
		}
	}()

	var lastSuccessfulSync time.Time
	electionCompleted := false
	runElection := func() {
		if releaseMasterLock == nil {
			stateDir := os.Getenv("XDG_STATE_HOME")
			if stateDir == "" {
				stateDir = filepath.Join(os.Getenv("HOME"), ".local", "state")
			}
			var lockErr error
			releaseMasterLock, lockErr = core.TryAcquireWatchlistLock(filepath.Join(stateDir, core.MytoolboxDirName, "watchlist-master"))
			if lockErr != nil {
				slog.Debug("Watchlist: another local process owns the election lock")
				p.SetMasterState(false, core.DaemonStatusFollowerLocalProcess)
				return
			}
		}
		hostname, err := os.Hostname()
		if err != nil || !core.ValidNodeID(hostname) {
			slog.Error("Watchlist: cannot identify node for master election", "hostname", hostname, "error", err)
			p.SetMasterState(false, core.DaemonStatusElectionUnavailable)
			return
		}
		now := time.Now().UTC()
		leaseRepoPath := p.cfg.Watchlist.LeaseRepoPath
		if err := core.SyncLeaseRepository(ctx, leaseRepoPath, hostname, priority, now); err != nil {
			slog.Error("Watchlist: failed to publish election lease", "error", err)
			if keepMaster, status := LeaseSyncFailureState(p.IsMaster.Load(), lastSuccessfulSync, now, electionCompleted); status != "" {
				p.SetMasterState(keepMaster, status)
			}
			return
		}
		lastSuccessfulSync = now
		electionCompleted = true
		winner, isMaster, err := core.ElectMaster(filepath.Join(leaseRepoPath, core.LeasesDirName), hostname, priority, now)
		if err != nil {
			slog.Error("Watchlist: failed to elect master", "error", err)
			p.SetMasterState(false, core.DaemonStatusElectionDegraded)
			return
		}
		switch {
		case isMaster:
			p.SetMasterState(true, core.DaemonStatusMaster)
		case winner == hostname:
			p.SetMasterState(false, core.DaemonStatusMasterCandidate)
		default:
			p.SetMasterState(false, core.FollowerDaemonStatus(winner))
		}
		slog.Debug("Watchlist: master election completed", "master", winner, "is_master", isMaster)
	}
	runElection()
	omnitray.Every(ctx, core.LeaseHeartbeatInterval, runElection)
}

func (p *Daemon) setStatus(status core.DaemonStatus) {
	p.Mu.Lock()
	changed := p.Status != status
	p.Status = status
	p.Mu.Unlock()
	if changed {
		slog.Info("Watchlist: election status changed", "status", string(status))
	}
}

func (p *Daemon) SetMasterState(isMaster bool, status core.DaemonStatus) {
	p.IsMaster.Store(isMaster)
	core.SetMasterNode(isMaster)
	p.setStatus(status)
}

func CorsMiddleware(next http.Handler) http.Handler {
	return http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		w.Header().Set("Access-Control-Allow-Origin", "*")
		w.Header().Set("Access-Control-Allow-Methods", "GET, POST, PUT, DELETE, OPTIONS, PATCH")
		w.Header().Set("Access-Control-Allow-Headers", "*")
		if r.Method == http.MethodOptions {
			w.WriteHeader(http.StatusOK)
			return
		}
		next.ServeHTTP(w, r)
	})
}
