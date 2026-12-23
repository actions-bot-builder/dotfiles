// Coordinates dotfiles git sync, conflict handling and status.

package dotfiles

import (
	"bufio"
	"bytes"
	"context"
	"errors"
	"fmt"
	"log/slog"
	"os"
	"path/filepath"
	"slices"
	"strings"
	"sync"
	"sync/atomic"
	"syscall"
	"time"

	"github.com/actions-bot-builder/dotfiles/libs/go-common/filelock"
	"github.com/actions-bot-builder/dotfiles/rclone-go/mytoolbox/config"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/types"
	"github.com/fsnotify/fsnotify"
	"github.com/samber/lo"
)

const defaultErrorThreshold uint32 = 5

// A quiet period of half a minute commits a burst of KDE writes once instead of
// every few seconds, which is also fewer windows in which the other machine can
// push first and turn the push into a rejection.
const (
	periodicDefault   = 5 * time.Minute
	maxRecentFiles    = 20
	syncQuietPeriod   = 30 * time.Second
	syncMaxWait       = time.Minute
	staleIndexLockAge = 60 * time.Second
)

// syncNetworkTimeout bounds one fetch or push. Without it a stalled SSH socket
// (a resume from sleep fires ForceSync before Wi-Fi is up) blocks the sync and
// the repo lock behind it for as long as the TCP stack waits.
const syncNetworkTimeout = 60 * time.Second

// maxPushAttempts bounds the fetch -> rebase -> push loop. A rejection means the
// other machine pushed first, which one extra round normally settles.
const maxPushAttempts = 3

// dotfilesRebaseLogPath lives in the cache directory: /tmp was world-readable,
// lost on reboot and overwritten by whichever instance ran last. It is a
// function so tests that set XDG_CACHE_HOME do not write the real one (a
// package-level value would have been resolved before any test ran).
func dotfilesRebaseLogPath() string {
	return config.AppCachePath("dotfiles-rebase.log")
}

const (
	gitSSHEnv        = "GIT_SSH_COMMAND=ssh -o ControlPath=none -o BatchMode=yes -o ConnectTimeout=10 -o ServerAliveInterval=10 -o ServerAliveCountMax=3"
	dotfilesSyncLock = filelock.DotfilesSyncLockName
	// dotfilesRebaseMarker records that this watcher started the rebase that is
	// in progress. Recovery only ever aborts a rebase carrying the marker, so a
	// rebase someone started by hand is never destroyed.
	dotfilesRebaseMarker = "dotfiles-sync.rebase"

	gitDirName           = ".git"
	gitIndexLockName     = "index.lock"
	gitRebaseMergeDir    = "rebase-merge"
	gitRebaseApplyDir    = "rebase-apply"
	gitRefRebaseHead     = "REBASE_HEAD"
	gitRefMergeHead      = "MERGE_HEAD"
	gitRefCherryPickHead = "CHERRY_PICK_HEAD"
	gitRefRevertHead     = "REVERT_HEAD"

	watchlistBaseRelDir      = ".config/mymedia"
	watchlistEventsRelDir    = watchlistBaseRelDir + "/events"
	watchlistLeasesRelDir    = watchlistBaseRelDir + "/leases"
	watchlistRecoveryRelDir  = watchlistBaseRelDir + "/recovery"
	watchlistEventsPrefix    = watchlistEventsRelDir + "/"
	watchlistLeasesPrefix    = watchlistLeasesRelDir + "/"
	watchlistSnapshotRelPath = watchlistBaseRelDir + "/snapshot.json"
	watchlistConfigRelPath   = watchlistBaseRelDir + "/config.json"
	watchlistCalendarRelPath = watchlistBaseRelDir + "/media.ics"
	watchlistMetadataRelPath = watchlistBaseRelDir + "/tvmaze_metadata.json"

	dotfilesErrorPrefix = "Error: "
	gitIndexLockedMsg   = "git index locked (another git process running)"
)

type DotfilesStatus string

const (
	dotfilesStatusErrorRepo    DotfilesStatus = dotfilesErrorPrefix + "Repo not found or git not configured"
	dotfilesStatusInitializing DotfilesStatus = DotfilesStatus(omnitray.PollerStatusInitializing)
	dotfilesStatusPaused       DotfilesStatus = "Paused"
	dotfilesStatusStopped      DotfilesStatus = "Stopped"
	dotfilesStatusSynced       DotfilesStatus = "Synced"
	dotfilesStatusDirty        DotfilesStatus = "Dirty"
	dotfilesStatusSyncing      DotfilesStatus = "Syncing..."
	dotfilesStatusWatching     DotfilesStatus = "Watching"
)

// Watcher manages debounced git auto-sync with fsnotify and exponential backoff.
type Watcher struct {
	pauseStatePath      string
	repoPath            string
	retryBaseDelay      time.Duration
	syncRequests        chan struct{}
	debounceEvents      chan struct{}
	indexLockErrorCount int
	gitProcessCheck     func() bool
	OnSyncSuccess       func()

	mu             sync.RWMutex
	state          watcherState
	syncing        atomic.Bool
	errorThreshold uint32
	OnSyncError    func(err error)
	StatusCh       chan struct{}
}

type watcherState struct {
	isSyncing         bool
	isPaused          bool
	currentStatus     DotfilesStatus
	latestFiles       []types.FileChange
	gitignorePatterns []string
	lastSyncTime      *time.Time
	lastError         string
	consecutiveErrors uint32
}

func NewWatcher(repoPath string) *Watcher {
	return newWatcher(repoPath, "")
}

// newWatcher optionally restores persistent pause state before any sync can run.
func newWatcher(repoPath, pauseStatePath string) *Watcher {
	paused := false
	if pauseStatePath != "" {
		var err error
		paused, err = loadPauseState(pauseStatePath)
		if err != nil {
			// Fail closed: unreadable or corrupt state must not silently resume sync.
			paused = true
			slog.Error("DotfilesWatcher: failed to load pause state; starting paused", "path", pauseStatePath, "error", err)
		}
	}

	status := dotfilesStatusInitializing
	if paused {
		status = dotfilesStatusPaused
	}

	return &Watcher{
		pauseStatePath: pauseStatePath,
		repoPath:       repoPath,
		retryBaseDelay: 2 * time.Second,
		syncRequests:   make(chan struct{}, 1),
		debounceEvents: make(chan struct{}, 1),
		errorThreshold: defaultErrorThreshold,
		state: watcherState{
			isPaused:      paused,
			currentStatus: status,
		},
		StatusCh: make(chan struct{}, 1),
	}
}

// readState derives a value from the watcher state under the read lock.
func readState[T any](w *Watcher, read func(*watcherState) T) T {
	w.mu.RLock()
	defer w.mu.RUnlock()
	return read(&w.state)
}

func (w *Watcher) SetOnSyncError(cb func(err error)) {
	w.mu.Lock()
	defer w.mu.Unlock()
	w.OnSyncError = cb
}

func (w *Watcher) SetOnSyncSuccess(cb func()) {
	w.mu.Lock()
	defer w.mu.Unlock()
	w.OnSyncSuccess = cb
}

func (w *Watcher) ConsecutiveErrors() uint32 {
	return readState(w, func(s *watcherState) uint32 { return s.consecutiveErrors })
}

// ErrorThreshold returns the consecutive errors tolerated before going critical.
func (w *Watcher) ErrorThreshold() uint32 {
	return readState(w, func(*watcherState) uint32 {
		if w.errorThreshold == 0 {
			return defaultErrorThreshold
		}
		return w.errorThreshold
	})
}

func (w *Watcher) SetErrorThreshold(threshold uint32) {
	w.mu.Lock()
	defer w.mu.Unlock()
	w.errorThreshold = threshold
}

func (w *Watcher) IsPaused() bool {
	return readState(w, func(s *watcherState) bool { return s.isPaused })
}

func (w *Watcher) CurrentStatus() DotfilesStatus {
	return readState(w, func(s *watcherState) DotfilesStatus { return s.currentStatus })
}

func (w *Watcher) LastSyncTime() *time.Time {
	return readState(w, func(s *watcherState) *time.Time { return s.lastSyncTime })
}

func (w *Watcher) LastError() string {
	return readState(w, func(s *watcherState) string { return s.lastError })
}

func (w *Watcher) LatestFiles() []types.FileChange {
	return readState(w, func(s *watcherState) []types.FileChange { return slices.Clone(s.latestFiles) })
}

func (w *Watcher) GitignorePatterns() []string {
	return readState(w, func(s *watcherState) []string { return slices.Clone(s.gitignorePatterns) })
}

func (w *Watcher) SetPaused(paused bool) {
	w.mu.Lock()
	changed := w.state.isPaused != paused
	if changed {
		if w.pauseStatePath != "" {
			if err := savePauseState(w.pauseStatePath, paused); err != nil {
				w.mu.Unlock()
				slog.Error("DotfilesWatcher: failed to persist pause state", "path", w.pauseStatePath, "paused", paused, "error", err)
				return
			}
		}
		w.state.isPaused = paused
		if paused {
			w.state.currentStatus = dotfilesStatusPaused
			slog.Debug("DotfilesWatcher: Paused")
		} else {
			w.state.currentStatus = dotfilesStatusWatching
			slog.Debug("DotfilesWatcher: Resumed")
		}
	}
	w.mu.Unlock()
	if !changed {
		return
	}

	gitignore := w.readGitignore()
	w.mu.Lock()
	w.state.gitignorePatterns = gitignore
	w.mu.Unlock()
	w.emitStatus()
	if !paused {
		omnitray.Signal(w.debounceEvents)
	}
}

func (w *Watcher) ForceSync() {
	w.mu.RLock()
	defer w.mu.RUnlock()
	if w.state.isSyncing || w.state.isPaused {
		return
	}
	w.queueSync()
}

func (w *Watcher) Run(ctx context.Context) {
	info, err := os.Stat(w.repoPath)
	if err != nil || !info.IsDir() || !w.checkGitConfig(ctx) {
		w.mu.Lock()
		w.state.currentStatus = dotfilesStatusErrorRepo
		w.mu.Unlock()
		w.emitStatus()
		<-ctx.Done()
		return
	}

	go w.runSyncWorker(ctx)

	w.mu.RLock()
	paused := w.state.isPaused
	w.mu.RUnlock()

	debounce := omnitray.NewDebounce(syncQuietPeriod, syncMaxWait)
	defer debounce.Stop()

	if paused {
		w.mu.Lock()
		w.state.currentStatus = dotfilesStatusPaused
		w.mu.Unlock()
		slog.Debug("DotfilesWatcher: Started in paused state")
		w.emitStatus()
	} else {
		if err := w.fetchLatestFiles(ctx); err != nil {
			slog.Warn("DotfilesWatcher: failed to fetch latest files", "error", err)
		}
		gitignore := w.readGitignore()
		w.mu.Lock()
		if w.state.isPaused {
			w.state.currentStatus = dotfilesStatusPaused
		} else {
			w.state.currentStatus = dotfilesStatusWatching
		}
		w.state.gitignorePatterns = gitignore
		w.mu.Unlock()
		w.emitStatus()
		if !w.IsPaused() {
			debounce.Trigger(time.Now())
		}
	}

	// Only the working tree is watched: .git is skipped by watchRepoDirectories,
	// so a commit or rebase this watcher performs cannot re-arm its own debounce.
	fsWatcher, err := fsnotify.NewWatcher()
	var fsCh <-chan fsnotify.Event
	var fsErrCh <-chan error
	if err == nil {
		if addErr := watchRepoDirectories(fsWatcher, w.repoPath); addErr != nil {
			slog.Warn("DotfilesWatcher: failed to watch repo directories", "path", w.repoPath, "error", addErr)
		}
		fsCh = fsWatcher.Events
		fsErrCh = fsWatcher.Errors
		defer func() {
			if closeErr := fsWatcher.Close(); closeErr != nil {
				slog.Warn("DotfilesWatcher: failed to close fsnotify watcher", "error", closeErr)
			}
		}()
	} else {
		slog.Warn("DotfilesWatcher: fsnotify unavailable, falling back to polling", "error", err)
	}

	periodicTicker := time.NewTicker(periodicDefault)
	defer periodicTicker.Stop()

	slog.Debug("DotfilesWatcher: Started", "repo", w.repoPath)
	for {
		select {
		case <-ctx.Done():
			w.flushOnShutdown()
			w.mu.Lock()
			w.state.currentStatus = dotfilesStatusStopped
			w.mu.Unlock()
			w.emitStatus()
			return
		case <-periodicTicker.C:
			if !w.IsPaused() {
				w.queueSync()
			}
		case <-w.debounceEvents:
			debounce.Trigger(time.Now())
		case <-debounce.C():
			if debounce.Due(time.Now()) {
				debounce.Reset()
				if !w.IsPaused() {
					w.queueSync()
				}
			}
		case evt, ok := <-fsCh:
			if !ok {
				continue
			}
			if evt.Has(fsnotify.Write) || evt.Has(fsnotify.Create) || evt.Has(fsnotify.Remove) || evt.Has(fsnotify.Rename) {
				if evt.Has(fsnotify.Create) {
					if info, statErr := os.Stat(evt.Name); statErr == nil && info.IsDir() {
						if addErr := watchRepoDirectories(fsWatcher, evt.Name); addErr != nil {
							slog.Warn("DotfilesWatcher: failed to watch new repo directory", "path", evt.Name, "error", addErr)
						}
					}
				}
				// A status probe during our own commit/rebase would race the sync
				// running in the worker, and a write to a gitignored file (logs,
				// caches, mpv history) is not a reason to fetch and rebase: only
				// an actual worktree change re-arms the debounce.
				if !w.syncing.Load() && w.refreshWorkingTreeStatus(ctx) {
					debounce.Trigger(time.Now())
				}
			}
		case fsErr, ok := <-fsErrCh:
			if ok {
				slog.Warn("DotfilesWatcher: fsnotify reported an error", "error", fsErr)
			}
		}
	}
}

func watchRepoDirectories(fsWatcher *fsnotify.Watcher, repoPath string) error {
	return filepath.WalkDir(repoPath, func(path string, entry os.DirEntry, err error) error {
		if err != nil {
			return err
		}
		if path != repoPath && entry.IsDir() && entry.Name() == gitDirName {
			return filepath.SkipDir
		}
		if entry.IsDir() {
			return fsWatcher.Add(path)
		}
		return nil
	})
}

func (w *Watcher) flushOnShutdown() {
	if w.IsPaused() {
		slog.Debug("DotfilesWatcher: skipping shutdown flush while paused")
		return
	}
	if !w.syncing.CompareAndSwap(false, true) {
		// An in-flight sync is running with the canceled plugin context, so it
		// aborts quickly. Wait for it and then take the slot: returning here
		// would leave changes made after that sync started uncommitted (and
		// unpushed) until the next startup.
		deadline := time.Now().Add(10 * time.Second)
		for w.syncing.Load() && time.Now().Before(deadline) {
			time.Sleep(100 * time.Millisecond)
		}
		if !w.syncing.CompareAndSwap(false, true) {
			slog.Warn("DotfilesWatcher: sync still running at shutdown; skipping final flush")
			return
		}
	}
	defer w.syncing.Store(false)
	if w.IsPaused() {
		return
	}
	shutdownCtx, cancel := context.WithTimeout(context.Background(), 15*time.Second)
	defer cancel()
	status, _ := w.runGitProbe(shutdownCtx, "status", "--porcelain=v2")
	unpushed, _ := w.runGitProbe(shutdownCtx, "log", "@{u}..HEAD", "--oneline")
	if strings.TrimSpace(status) != "" || strings.TrimSpace(unpushed) != "" {
		slog.Info("DotfilesWatcher: Flushing uncommitted changes and unpushed commits before shutdown")
		_ = w.doSync(shutdownCtx)
	}
}

// refreshWorkingTreeStatus updates the tray status and reports whether the
// worktree has changes git would commit (gitignored files do not count).
func (w *Watcher) refreshWorkingTreeStatus(ctx context.Context) bool {
	output, err := w.runGitProbe(ctx, "status", "--porcelain=v2")
	if err != nil {
		slog.Warn("DotfilesWatcher: failed to check working tree status", "error", err)
		return false
	}
	dirty := strings.TrimSpace(output) != ""

	w.mu.Lock()
	defer w.mu.Unlock()
	status := w.state.currentStatus
	if status != dotfilesStatusWatching && status != dotfilesStatusSynced && status != dotfilesStatusDirty {
		return dirty
	}
	switch {
	case dirty:
		w.state.currentStatus = dotfilesStatusDirty
	case status != dotfilesStatusDirty:
		return dirty
	case w.state.lastSyncTime != nil:
		w.state.currentStatus = dotfilesStatusSynced
	default:
		w.state.currentStatus = dotfilesStatusWatching
	}
	if w.state.currentStatus != status {
		w.emitStatus()
	}
	return dirty
}

func (w *Watcher) runSyncWorker(ctx context.Context) {
	for {
		select {
		case <-ctx.Done():
			return
		case <-w.syncRequests:
			w.performSync(ctx)
		}
	}
}

func (w *Watcher) queueSync() { omnitray.Signal(w.syncRequests) }

func (w *Watcher) performSync(ctx context.Context) {
	if w.IsPaused() || !w.syncing.CompareAndSwap(false, true) {
		return
	}

	w.mu.Lock()
	if w.state.isPaused {
		w.mu.Unlock()
		w.syncing.Store(false)
		return
	}
	w.state.isSyncing = true
	w.state.currentStatus = dotfilesStatusSyncing
	w.mu.Unlock()
	w.emitStatus()

	err := w.doSync(ctx)

	gitignore := w.readGitignore()
	w.mu.Lock()
	w.state.isSyncing = false
	if err == nil {
		w.state.currentStatus = dotfilesStatusSynced
		now := time.Now().UTC()
		w.state.lastSyncTime = &now
		w.state.lastError = ""
		w.state.consecutiveErrors = 0
	} else {
		w.state.consecutiveErrors++
		w.state.currentStatus = DotfilesStatus(dotfilesErrorPrefix + err.Error())
		w.state.lastError = err.Error()
	}
	if w.state.isPaused {
		w.state.currentStatus = dotfilesStatusPaused
	}
	w.state.gitignorePatterns = gitignore
	onErr := w.OnSyncError
	onSuccess := w.OnSyncSuccess
	w.mu.Unlock()
	w.emitStatus()

	if err == nil && onSuccess != nil {
		onSuccess()
	} else if err != nil && onErr != nil && !isTransientError(err) {
		onErr(err)
	}

	// The slot is released before this check on purpose: Run's fsCh handler
	// drops the events it sees while syncing, so an edit made during the push
	// (seconds of network) was never probed and would wait for the periodic
	// tick. Anything dropped is already on disk by now, so the probe sees it;
	// anything arriving after the store takes the normal path in Run.
	w.syncing.Store(false)
	if err == nil && !w.IsPaused() && w.refreshWorkingTreeStatus(ctx) {
		omnitray.Signal(w.debounceEvents)
	}
}

// SyncRequired performs one canonical synchronization and reports its result.
// Startup callers must not continue when this returns an error.
func (w *Watcher) SyncRequired(ctx context.Context) error {
	if w.IsPaused() {
		slog.Info("DotfilesWatcher: sync is paused; skipping required startup synchronization")
		return nil
	}
	if w.bootReadinessConfirmed() {
		slog.Info("DotfilesWatcher: boot readiness already confirmed; skipping required startup synchronization")
		return nil
	}
	if err := w.doSync(ctx); err != nil {
		return fmt.Errorf("dotfiles-sync synchronization failed: %w", err)
	}
	return nil
}

func (w *Watcher) doSync(ctx context.Context) error {
	unlockRepo, err := w.lockRepo(ctx)
	if err != nil {
		return err
	}
	defer unlockRepo()

	// Clear a stale index.lock first: it also blocks the `git rebase --abort`
	// that the next step needs, so a crash that left both would never recover.
	if err := w.clearStaleIndexLock(ctx); err != nil {
		return err
	}
	if err := w.recoverInterruptedRebase(ctx); err != nil {
		return err
	}
	if err := w.checkGitLocks(ctx); err != nil {
		return err
	}

	for attempt := 1; attempt <= maxPushAttempts; attempt++ {
		if err := w.commitAndRebase(ctx); err != nil {
			return err
		}
		pushErr := w.pushAheadCommits(ctx)
		if pushErr == nil {
			break
		}
		if !isRejectedPush(pushErr.Error()) || attempt == maxPushAttempts {
			return fmt.Errorf("push failed: %w", pushErr)
		}
		// The other machine pushed inside our fetch..push window. Fetching again
		// is the fix; retrying the same push can only fail again.
		slog.Info("DotfilesWatcher: push rejected, refetching and retrying", "attempt", attempt)
	}

	if err := w.fetchLatestFiles(ctx); err != nil {
		slog.Warn("DotfilesWatcher: failed to refresh latest files after sync", "error", err)
	}
	return nil
}

// lockRepo serialises every writer of the dotfiles-sync worktree on the same
// file dotfiles-sync-gate and the rclone plugin flock. The loop polls because
// filelock.LockPaths blocks inside flock(2) and would ignore ctx cancellation.
func (w *Watcher) lockRepo(ctx context.Context) (func(), error) {
	gitDir, err := resolveGitDirPath(w.repoPath)
	if err != nil {
		return nil, fmt.Errorf("resolve git directory: %w", err)
	}
	lockPath := filepath.Join(gitDir, dotfilesSyncLock)
	for {
		unlock, err := filelock.TryLockPaths(lockPath)
		if err == nil {
			return unlock, nil
		}
		if !errors.Is(err, syscall.EWOULDBLOCK) {
			return nil, fmt.Errorf("lock %s: %w", lockPath, err)
		}
		select {
		case <-ctx.Done():
			return nil, ctx.Err()
		case <-time.After(250 * time.Millisecond):
		}
	}
}

// commitAndRebase publishes local edits and replays them on top of upstream.
func (w *Watcher) commitAndRebase(ctx context.Context) error {
	fetchCtx, cancel := context.WithTimeout(ctx, syncNetworkTimeout)
	_, err := w.runGitCommand(fetchCtx, []string{"git", "fetch"}, 4)
	cancel()
	if err != nil {
		return fmt.Errorf("fetch failed: %w", err)
	}

	unlockWatchlist, err := lockWatchlistFiles(w.repoPath)
	if err != nil {
		return fmt.Errorf("lock watchlist during Git working-tree update: %w", err)
	}
	defer unlockWatchlist()

	if _, err := w.runGitCommand(ctx, []string{"git", "add", "-A"}, 1); err != nil {
		return fmt.Errorf("git add: %w", err)
	}

	// Refuse to commit conflict markers. `git diff --cached --check` is not
	// usable here: it fails on the trailing whitespace that KDE .rc files and
	// JSON carry, which would block every commit instead of only a broken one.
	markers, err := w.stagedConflictMarkers(ctx)
	if err != nil {
		return fmt.Errorf("scan staged files: %w", err)
	}
	if len(markers) > 0 {
		return fmt.Errorf("merge conflict: conflict markers in %s", strings.Join(markers, ", "))
	}

	output, err := w.runGitCommand(ctx, []string{"git", "status", "--porcelain=v2"}, 1)
	if err != nil {
		return fmt.Errorf("git status: %w", err)
	}
	if strings.TrimSpace(output) != "" {
		hostname, _ := os.Hostname()
		if hostname == "" {
			hostname = "unknown"
		}
		msg := fmt.Sprintf("Auto-sync from %s", hostname)
		if _, err := w.runGitCommand(ctx, []string{"git", "commit", "-m", msg}, 1); err != nil {
			return fmt.Errorf("git commit: %w", err)
		}
	}

	// No --autostash: the tree was just committed, so an autostash only catches
	// writes that landed after the commit (KWin does this constantly), and a
	// conflicting pop leaves markers in a worktree whose rebase already finished.
	if err := w.writeRebaseMarker(); err != nil {
		return err
	}
	out, rebaseErr := w.runGitCommand(ctx, []string{"git", "rebase", "@{u}"}, 1)
	logContent := out
	if rebaseErr != nil {
		logContent += "\nError: " + rebaseErr.Error()
	}
	if rebaseErr != nil || strings.TrimSpace(out) != "" {
		w.writeRebaseLog(logContent)
	}
	if rebaseErr == nil {
		w.clearRebaseMarker()
		return nil
	}

	lower := strings.ToLower(logContent)
	if strings.Contains(lower, "conflict") {
		if recovered, recoveryErr := w.resolveWatchlistRebaseConflict(ctx); recovered && recoveryErr == nil {
			slog.Info("DotfilesWatcher: resolved watchlist event-store rebase conflict")
			w.clearRebaseMarker()
			return nil
		} else if recoveryErr != nil {
			slog.Warn("DotfilesWatcher: watchlist conflict recovery failed", "error", recoveryErr)
		}
	}
	w.abortRebase(ctx)
	if strings.Contains(lower, "conflict") {
		return fmt.Errorf("merge conflict: %w", rebaseErr)
	}
	return fmt.Errorf("rebase failed: %w", rebaseErr)
}

// pushAheadCommits pushes only when there is something to push.
func (w *Watcher) pushAheadCommits(ctx context.Context) error {
	output, err := w.runGitCommand(ctx, []string{"git", "log", "@{u}..HEAD", "--oneline"}, 1)
	if err != nil {
		return fmt.Errorf("git log: %w", err)
	}
	if strings.TrimSpace(output) == "" {
		return nil
	}
	pushCtx, cancel := context.WithTimeout(ctx, syncNetworkTimeout)
	defer cancel()
	_, err = w.runGitCommand(pushCtx, []string{"git", "push"}, 4)
	return err
}

// stagedConflictMarkers lists staged text files that still contain a conflict
// marker pair.
func (w *Watcher) stagedConflictMarkers(ctx context.Context) ([]string, error) {
	output, err := w.runGitCommand(ctx, []string{"git", "diff", "--cached", "--name-only", "-z", "--diff-filter=AM"}, 1)
	if err != nil {
		return nil, err
	}
	var markers []string
	for _, relPath := range strings.Split(output, "\x00") {
		if relPath == "" {
			continue
		}
		if hasConflictMarkers(filepath.Join(w.repoPath, filepath.FromSlash(relPath))) {
			markers = append(markers, relPath)
		}
	}
	return markers, nil
}

func hasConflictMarkers(path string) bool {
	data, err := os.ReadFile(path)
	if err != nil || bytes.IndexByte(data, 0) >= 0 {
		return false
	}
	for _, line := range strings.Split(string(data), "\n") {
		if strings.HasPrefix(line, "<<<<<<< ") || strings.HasPrefix(line, ">>>>>>> ") {
			return true
		}
	}
	return false
}

func (w *Watcher) writeRebaseLog(content string) {
	logPath := dotfilesRebaseLogPath()
	if err := os.MkdirAll(filepath.Dir(logPath), 0o700); err != nil {
		slog.Warn("DotfilesWatcher: failed to create the rebase log directory", "error", err)
		return
	}
	if err := os.WriteFile(logPath, []byte(content), 0o600); err != nil {
		slog.Warn("DotfilesWatcher: failed to write the rebase log", "error", err)
	}
}

func (w *Watcher) fetchLatestFiles(ctx context.Context) error {
	cmd := newGitCommand(ctx, w.repoPath, "git", "log", "--name-status", "--pretty=format:", "-n", fmt.Sprint(maxRecentFiles))

	stdout, err := cmd.StdoutPipe()
	if err != nil {
		return fmt.Errorf("create git log stdout pipe: %w", err)
	}
	if err := cmd.Start(); err != nil {
		return fmt.Errorf("start git log: %w", err)
	}

	var lines []string
	scanner := bufio.NewScanner(stdout)
	for scanner.Scan() {
		lines = append(lines, scanner.Text())
	}
	if err := scanner.Err(); err != nil {
		return fmt.Errorf("scan git log output: %w", err)
	}
	if err := cmd.Wait(); err != nil {
		if ctx.Err() != nil {
			return ctx.Err()
		}
		return fmt.Errorf("wait for git log: %w", err)
	}
	changes := lo.FilterMap(lines, func(line string, _ int) (types.FileChange, bool) {
		// --name-status emits tab-separated fields. Splitting on whitespace
		// truncated paths containing spaces; the last field is the path (for a
		// rename/copy line it is the new name, the one worth surfacing).
		parts := strings.Split(line, "\t")
		if len(parts) < 2 {
			return types.FileChange{}, false
		}
		status := strings.TrimSpace(parts[0])
		if status == "" {
			return types.FileChange{}, false
		}
		return types.FileChange{Path: parts[len(parts)-1], Status: types.FileStatus(status[0])}, true
	})
	result := lo.Take(lo.UniqBy(changes, func(change types.FileChange) string { return change.Path }), maxRecentFiles)

	w.mu.Lock()
	w.state.latestFiles = result
	w.mu.Unlock()
	return nil
}

func (w *Watcher) readGitignore() []string {
	path := filepath.Join(w.repoPath, ".gitignore")
	f, err := os.Open(path)
	if err != nil {
		return nil
	}
	defer func() {
		if closeErr := f.Close(); closeErr != nil {
			slog.Warn("DotfilesWatcher: failed to close .gitignore", "path", path, "error", closeErr)
		}
	}()
	var patterns []string
	scanner := bufio.NewScanner(f)
	for scanner.Scan() {
		line := strings.TrimSpace(scanner.Text())
		if line != "" && !strings.HasPrefix(line, "#") {
			patterns = append(patterns, line)
		}
	}
	if err := scanner.Err(); err != nil {
		slog.Warn("DotfilesWatcher: failed to read .gitignore", "path", path, "error", err)
	}
	return patterns
}

func (w *Watcher) emitStatus() { omnitray.Signal(w.StatusCh) }

func firstLineOf(s string) string {
	if idx := strings.Index(s, "\n"); idx >= 0 {
		return strings.TrimSpace(s[:idx])
	}
	return strings.TrimSpace(s)
}
