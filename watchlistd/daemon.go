// Process lifecycle: HTTP listener, leader election, background jobs, shutdown.

package watchlist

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
	"github.com/actions-bot-builder/dotfiles/watchlistd/internal/config"
)

type Daemon struct {
	cfg      *config.Settings
	mu       watchlistRWMutex
	status   daemonStatus
	addr     string
	lan      *LANService
	isMaster atomic.Bool
	health   backgroundHealth
	actions  sync.Map
	// Prevent overlapping passes from fetching the same stale title twice.
	relatedRefreshMu watchlistMutex
	// Built by the API server so the startup pass and the daemon action share
	// the client that serializes Wikidata requests.
	related *wikidataClient
	// Item ratings are local derived data shared by the API and scheduled worker.
	itemRatingsMu watchlistMutex
	itemRatings   *itemRatingsCache

	// testWrapHandler lets tests observe requests through the real server.
	testWrapHandler func(http.Handler) http.Handler
}

const (
	defaultWatchlistAddr     = "127.0.0.1:8787"
	watchlistShutdownTimeout = 5 * time.Second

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
		status: daemonStatusRunning,
		addr:   defaultWatchlistAddr,
	}
}

func (p *Daemon) ratingsCache() *itemRatingsCache {
	p.itemRatingsMu.Lock()
	defer p.itemRatingsMu.Unlock()
	if p.itemRatings == nil {
		p.itemRatings = newItemRatingsCacheAt(getProviderCheckCachePath(itemRatingsFileName))
	}
	return p.itemRatings
}

func (p *Daemon) Run(ctx context.Context) error {
	addr := p.addr
	if addr == "" {
		addr = defaultWatchlistAddr
	}
	listener, err := net.Listen("tcp", addr)
	if err != nil {
		return fmt.Errorf("listen on %s: %w", addr, err)
	}
	defer func() { _ = listener.Close() }()
	return p.serve(ctx, listener)
}

func (p *Daemon) serve(ctx context.Context, listener net.Listener) error {
	ctx, cancel := context.WithCancel(ctx)
	defer cancel()

	resetWatchlistBackgroundJobTracking()

	if err := configureEventStoreFromSnapshot(ctx, &p.health); err != nil {
		return fmt.Errorf("initialize watchlist event storage: %w", err)
	}

	// Peer discovery is always on; the media server stays off until another
	// watchlistd host on the LAN asks this one to serve.
	p.lan = NewLANService(getBaseDir())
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

	validatedHandler, api, err := newWatchlistRouterWithLAN(ctx, p.cfg, p.lan, p.ratingsCache(), &p.health)
	if err != nil {
		return fmt.Errorf("initialize watchlist API: %w", err)
	}
	api.maintenance = func(action maintenanceAction) (int, apiErrorCode, string) {
		return p.runMaintenance(ctx, action)
	}
	p.related = api.wikidata()
	// Torrent streaming shares this process: one bounded in-memory piece cache
	// instead of a second daemon holding whole files. The client is created on
	// the first stream.
	torrents := newTorrentService(torrentServiceConfig{})
	defer torrents.Close()

	// Torrent search runs in the daemon because it already owns the torrent
	// client and reads the same mymedia config.json for the Jackett settings.
	search := newLiveTorrentSearchService(nil, nil)
	api.torrents = torrents
	api.torrentSearch = search

	mux := http.NewServeMux()
	torrents.RegisterStreamRoutes(mux)
	mux.Handle("POST /internal/dotfiles-synced", localIntent(p.dotfilesSynced))
	mux.Handle("/", validatedHandler)
	handler := corsMiddleware(mux)
	if p.testWrapHandler != nil {
		handler = p.testWrapHandler(handler)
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
	deadline := time.Now().Add(watchlistShutdownTimeout)
	shutdownCtx, stop := context.WithDeadline(context.Background(), deadline)
	defer stop()
	if err := server.Shutdown(shutdownCtx); err != nil {
		slog.Warn("Watchlist: API server shutdown did not complete cleanly", "error", err)
		_ = server.Close()
	}
	if !waitForWatchlistBackgroundJobsUntil(deadline) {
		slog.Warn("Watchlist: background jobs did not finish before shutdown deadline", "timeout", watchlistShutdownTimeout)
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
	workers.Go(func() { p.runMasterElection(ctx) })

	p.exportLocalAvailability(ctx, "startup")
	p.exportLocalWatchHistory(ctx, "startup")
	workers.Go(func() { p.refreshRelatedTitlesBackground(ctx, false) })
	// The mpv log is an opt-in fallback for players that cannot POST playback;
	// replaying it by default can overwrite newer reported resume positions.
	if mpvLogFallbackEnabled() {
		workers.Go(func() {
			watchMpvHistoryLog(ctx, getBaseDir(), GetMpvHistoryPath(), func(err error) {
				p.recordExportResult(ctx, jobLocalWatchHistory, "Local watch history export failed", err)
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
	workers.Go(func() { localPathsFor(getBaseDir()) })
	workers.Go(func() { omnitray.Every(ctx, idleMemoryCleanupInterval, CleanupMemory) })

	for {
		if err := SyncCalendar(ctx, p.cfg.DotfilesWatcher.RepoPath, false); err != nil {
			if errors.Is(err, ErrCalendarPublishDeferred) {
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
		p.runPeriodicProviderChecks(ctx)

		CleanupMemory()

		if !omnitray.SleepContext(ctx, providerCheckCycleInterval) {
			return
		}
	}
}

func (p *Daemon) exportLocalAvailability(ctx context.Context, phase string) {
	if _, err := ExportLocalAvailability(ctx, getBaseDir(), "", false); err != nil {
		slog.Error("Watchlist: local availability export failed", "phase", phase, "error", err)
		p.recordExportResult(ctx, jobLocalAvailability, "Local media availability export failed", err)
		return
	}
	p.health.succeed(jobLocalAvailability)
}

func (p *Daemon) exportLocalWatchHistory(ctx context.Context, phase string) {
	if _, err := ExportLocalWatchHistory(ctx, getBaseDir(), "", false); err != nil {
		slog.Error("Watchlist: local watch history export failed", "phase", phase, "error", err)
		p.recordExportResult(ctx, jobLocalWatchHistory, "Local watch history export failed", err)
		return
	}
	p.health.succeed(jobLocalWatchHistory)
}

func (p *Daemon) recordExportResult(ctx context.Context, job backgroundJob, title string, err error) {
	if err == nil {
		p.health.succeed(job)
		return
	}
	reportOperationalIssue(ctx, &p.health, job, title, err)
}

// runPeriodicProviderChecks is one scheduled pass: calendar, TVMaze, then AniList.
func (p *Daemon) runPeriodicProviderChecks(ctx context.Context) {
	repoPath := p.cfg.DotfilesWatcher.RepoPath
	healthChanged := false

	if err := SyncCalendar(ctx, repoPath, false); err != nil {
		if errors.Is(err, ErrCalendarPublishDeferred) {
			// Neither a failure nor a success: leave the state alone.
			slog.Debug("Watchlist: calendar publish deferred until dotfiles sync completes")
		} else {
			slog.Error("Watchlist: background calendar sync failed", "error", err)
			healthChanged = p.health.fail(jobCalendar, err) || healthChanged
		}
	} else {
		healthChanged = p.health.succeed(jobCalendar) || healthChanged
	}

	// Refresh per-node sidecars before the master-only provider checks.
	p.refreshRelatedTitlesBackground(ctx, false)

	if !p.isMaster.Load() {
		slog.Debug("Watchlist: skipping periodic provider checks because this node is not master")
		p.reportBackgroundHealth(healthChanged)
		return
	}

	ctx = p.masterPublicationContext(ctx)
	updated, showFailures := CheckAllShowsReport(ctx, repoPath, TriggerUpdatesPayload{})
	if updated > 0 {
		slog.Info("Watchlist: Periodic TVMaze check completed", "updated", updated)
	}
	if len(showFailures) > 0 {
		slog.Warn("Watchlist: periodic TVMaze check had failures",
			"failures", len(showFailures), "first", showFailures[0])
		healthChanged = p.health.fail(jobTVMaze, scanFailure(jobTVMaze, showFailures)) || healthChanged
	} else {
		healthChanged = p.health.succeed(jobTVMaze) || healthChanged
	}

	// Scan before the repair pass: a phantom count written by an older build or
	// a provider regression must raise the warning even though the sweep below
	// heals it. The next clean pass clears the warning.
	seasonIssues, seasonErr := WatchOrderSeasonCountIssues(getBaseDir())
	switch {
	case seasonErr != nil:
		slog.Error("Watchlist: failed to scan watch order season counts", "error", seasonErr)
		healthChanged = reportOperationalIssue(ctx, &p.health, jobWatchOrderCounts,
			"Anime watch-order counts need attention",
			fmt.Errorf("scan watch order season counts: %w", seasonErr)) || healthChanged
	case len(seasonIssues) > 0:
		slog.Warn("Watchlist: watch order count includes unaired seasons",
			"shows", len(seasonIssues), "first", seasonIssues[0].Error())
		healthChanged = reportOperationalIssue(ctx, &p.health, jobWatchOrderCounts,
			"Anime watch-order counts need attention",
			fmt.Errorf("%d watch order count(s) include unaired seasons: %s",
				len(seasonIssues), seasonIssues[0].Error())) || healthChanged
	default:
		healthChanged = p.health.succeed(jobWatchOrderCounts) || healthChanged
	}

	animeUpdated, animeFailures := CheckAllAnimeWatchOrdersReportErrors(ctx, getBaseDir(), false)
	if animeUpdated > 0 {
		slog.Debug("Watchlist: Periodic Anime Watch Order check completed", "updated", animeUpdated)
	}
	if len(animeFailures) > 0 {
		slog.Warn("Watchlist: periodic anime check had failures",
			"failures", len(animeFailures), "first", animeFailures[0])
		healthChanged = p.health.fail(jobAniList, scanFailure(jobAniList, animeFailures)) || healthChanged
	} else {
		healthChanged = p.health.succeed(jobAniList) || healthChanged
	}

	// Stale scores are refetched here, on the provider-check cycle, so opening a
	// details panel never costs a provider lookup.
	if refreshed := p.ratingsCache().refreshAll(ctx); refreshed > 0 {
		slog.Info("Watchlist: ratings refreshed", "items", refreshed)
	}

	if err := compactConfiguredStore(ctx, true); err != nil {
		slog.Error("Watchlist: event-store compaction failed", "error", err)
	}

	p.reportBackgroundHealth(healthChanged)
}

func (p *Daemon) refreshRelatedTitles(ctx context.Context, force bool) (int, []error) {
	if p.related == nil {
		return 0, nil
	}
	p.relatedRefreshMu.Lock()
	defer p.relatedRefreshMu.Unlock()
	return RefreshRelatedTitles(ctx, getBaseDir(), force, p.related.FetchRelatedTitles)
}

func (p *Daemon) refreshRelatedTitlesBackground(ctx context.Context, force bool) {
	updated, failures := p.refreshRelatedTitles(ctx, force)
	if len(failures) > 0 {
		slog.Warn("Watchlist: related titles refresh had failures",
			"updated", updated, "failures", len(failures), "first", failures[0], "force", force)
	}
}

// scanFailure folds per-title failures into one error; all-benign passes do not warn.
func scanFailure(job backgroundJob, failures []error) error {
	var permanent []error
	for _, err := range failures {
		if err == nil || isBenignBackgroundError(err) {
			continue
		}
		permanent = append(permanent, err)
	}
	if len(permanent) == 0 {
		return fmt.Errorf("%w: %s pass only had expected failures", errProviderTransient, job)
	}
	return fmt.Errorf("%d title(s) failed, first: %w", len(permanent), permanent[0])
}

func (p *Daemon) reportBackgroundHealth(changed bool) {
	if !changed {
		return
	}
	if p.health.warning() {
		slog.Warn("Watchlist: background updates are failing",
			"failures", p.health.summary())
	} else {
		slog.Info("Watchlist: background updates recovered")
	}
}

func configureEventStoreFromSnapshot(ctx context.Context, health *backgroundHealth) error {
	SetEventStore(nil)
	baseDir := getBaseDir()
	snapshotPath := filepath.Join(baseDir, snapshotFilename)
	eventsPath := filepath.Join(baseDir, eventsDirName)
	_, snapshotErr := os.Stat(snapshotPath)
	_, eventsErr := os.Stat(eventsPath)
	if snapshotErr != nil && !os.IsNotExist(snapshotErr) {
		return fmt.Errorf("inspect event-store snapshot: %w", snapshotErr)
	}
	if eventsErr != nil && !os.IsNotExist(eventsErr) {
		return fmt.Errorf("inspect event-store journals: %w", eventsErr)
	}
	if os.IsNotExist(snapshotErr) && os.IsNotExist(eventsErr) {
		return fmt.Errorf("watchlist event store is missing in %q: neither events/ nor %s exists", baseDir, snapshotFilename)
	}
	hostname, err := os.Hostname()
	if err != nil {
		return fmt.Errorf("resolve local hostname: %w", err)
	}
	store, err := NewJSONLStore(getBaseDir(), hostname)
	if err != nil {
		return err
	}
	store.health = health
	// Journals are the source of truth: validating readability before exposing
	// the store makes an unreadable one fail startup instead of serving empty.
	if _, err := store.LoadState(ctx); err != nil {
		return fmt.Errorf("load watchlist event store: %w", err)
	}
	SetEventStore(store)
	if _, err := withStorageLockErr(func() (struct{}, error) {
		return struct{}{}, recoverPendingPatchLocked()
	}); err != nil {
		return fmt.Errorf("recover pending watchlist patch: %w", err)
	}
	// Lets an older client stop before it rewrites these files.
	if err := RecordContractRevision(); err != nil {
		slog.Warn("Watchlist: could not publish the data contract revision", "error", err)
	}
	return nil
}

func leaseSyncFailureState(isMaster bool, lastSuccessfulSync, now time.Time, electionCompleted bool) (keepMaster bool, status daemonStatus) {
	if isMaster {
		if now.Sub(lastSuccessfulSync) <= LeaseLivenessWindow {
			return true, daemonStatusMasterLeaseSyncPending
		}
		return false, daemonStatusElectionDegraded
	}
	if !electionCompleted {
		return false, daemonStatusElectionPendingLeaseSyncFailed
	}
	return false, ""
}

func (p *Daemon) runMasterElection(ctx context.Context) {
	if currentEventStore() == nil {
		p.setMasterState(false, daemonStatusEventStoreUnavailable)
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
			releaseMasterLock, lockErr = tryAcquireWatchlistLock(filepath.Join(stateDir, mytoolboxDirName, "watchlist-master"))
			if lockErr != nil {
				slog.Debug("Watchlist: another local process owns the election lock")
				p.setMasterState(false, daemonStatusFollowerLocalProcess)
				return
			}
		}
		hostname, err := os.Hostname()
		if err != nil || !validNodeID(hostname) {
			slog.Error("Watchlist: cannot identify node for master election", "hostname", hostname, "error", err)
			p.setMasterState(false, daemonStatusElectionUnavailable)
			return
		}
		now := time.Now().UTC()
		leaseRepoPath := p.cfg.Watchlist.LeaseRepoPath
		if err := syncLeaseRepository(ctx, leaseRepoPath, hostname, priority, now); err != nil {
			slog.Error("Watchlist: failed to publish election lease", "error", err)
			if keepMaster, status := leaseSyncFailureState(p.isMaster.Load(), lastSuccessfulSync, now, electionCompleted); status != "" {
				p.setMasterState(keepMaster, status)
			}
			return
		}
		lastSuccessfulSync = now
		electionCompleted = true
		winner, isMaster, err := ElectMaster(filepath.Join(leaseRepoPath, leasesDirName), hostname, priority, now)
		if err != nil {
			slog.Error("Watchlist: failed to elect master", "error", err)
			p.setMasterState(false, daemonStatusElectionDegraded)
			return
		}
		switch {
		case isMaster:
			p.setMasterState(true, daemonStatusMaster)
		case winner == hostname:
			p.setMasterState(false, daemonStatusMasterCandidate)
		default:
			p.setMasterState(false, followerDaemonStatus(winner))
		}
		slog.Debug("Watchlist: master election completed", "master", winner, "is_master", isMaster)
	}
	runElection()
	omnitray.Every(ctx, LeaseHeartbeatInterval, runElection)
}

func (p *Daemon) setStatus(status daemonStatus) {
	p.mu.Lock()
	changed := p.status != status
	p.status = status
	p.mu.Unlock()
	if changed {
		slog.Info("Watchlist: election status changed", "status", string(status))
	}
}

func (p *Daemon) setMasterState(isMaster bool, status daemonStatus) {
	p.isMaster.Store(isMaster)
	setMasterNode(isMaster)
	p.setStatus(status)
}

func corsMiddleware(next http.Handler) http.Handler {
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
