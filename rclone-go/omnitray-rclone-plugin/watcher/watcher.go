// Main rclone bisync watcher state machine.

package watcher

import (
	"context"
	"log/slog"
	"os"
	"path/filepath"
	"sort"
	"strings"
	"sync"
	"sync/atomic"
	"time"

	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/config"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/history"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/types"
	"github.com/samber/lo"
)

// Watcher orchestrates rclone bisync operations across configured remotes.
type Watcher struct {
	// Cfg is the application configuration (read-only after construction).
	Cfg              *config.AppConfig
	rcloneExecutable string
	mu               sync.RWMutex
	state            watcherState
	// TriggerCh accepts commands to enqueue for execution.
	TriggerCh      chan QueuedCommand
	controlCh      chan watcherControl
	snapshotDoneCh chan snapshotBuilt
	statusUpdateCh chan struct{}
	snapshot       atomic.Pointer[watcherSnapshot]

	// Interfaces (dependency injection for testability)
	commander        Commander
	markerRetryDelay time.Duration
	notifier         Notifier
	historyProvider  HistoryProvider
	lsjsonCache      LsjsonCache
	syncLocker       SyncLocker

	onNotificationMu sync.RWMutex
	onSyncSuccess    func(localPath, remotePath string)

	// configPaths caches each remote's symlink-resolved rclone config path;
	// see rcloneConfigPath.
	configPathsMu sync.Mutex
	configPaths   map[string]string

	diskStateMu    sync.Mutex
	dolphinRootsMu sync.Mutex

	// Remote change notification workers.
	remoteChangeCh      chan string
	changeNotifySpawner changeNotifySpawner
	changeNotifyMu      sync.Mutex
	changeNotifyRootCtx context.Context
	changeNotifyCancel  context.CancelFunc
}

type watcherState struct {
	running        bool
	commandQueues  map[string][]QueuedCommand
	activeCommands map[string]CommandType

	syncCancels        map[string]context.CancelFunc
	changedPaths       map[string]bool
	remoteChangedPaths map[string]bool
	nextPendingVersion uint64
	resolvedPaths      map[string]string
	remoteStatuses     map[string]RemoteStatus
	remotes            map[string]*RemoteState
}

// RemoteState holds mutable runtime state for a single remote.
type RemoteState struct {
	LastSyncTime               time.Time
	LastAttemptTime            time.Time
	LastOKSyncTime             time.Time
	ConsecutiveErrors          uint32
	AuthRetryCount             uint32
	IsPaused                   bool
	IsMarkerError              bool
	HasHashWarning             bool
	SyncStartTime              time.Time
	RuntimeMarkerOverrides     string
	AboutInfo                  *aboutCacheEntry
	LatestFiles                []types.FileChange
	LatestFilesFetchedAt       time.Time
	SyncHistory                []SyncHistoryEntry
	DuplicateFiles             []string
	PendingPaths               map[string]uint64
	InFlightPendingPaths       map[string]uint64
	RemoteHistoryPaths         map[string]uint64
	InFlightRemoteHistoryPaths map[string]uint64
	SnapshotBuildSeq           uint64
	hasPendingDelayedBisync    bool
	delayedBisyncCmd           *QueuedCommand
	// ChangeNotifyAuthError marks a change listener stopped by an OAuth failure.
	ChangeNotifyAuthError bool
	// ProviderDegraded means the backend's public status page reports trouble,
	// explaining a transient sync failure.
	ProviderDegraded bool
}

func (s *watcherState) getRemoteState(localPath string) *RemoteState {
	if s.remotes == nil {
		s.remotes = make(map[string]*RemoteState)
	}
	rs, ok := s.remotes[localPath]
	if !ok {
		rs = &RemoteState{}
		s.remotes[localPath] = rs
	}
	return rs
}

// peekRemoteState returns the remote state without mutating the map so
// callers holding only RLock never perform a concurrent map write.
func (s *watcherState) peekRemoteState(localPath string) *RemoteState {
	if s.remotes == nil {
		return nil
	}
	return s.remotes[localPath]
}

// withRemoteState runs fn while holding the write lock, passing the remote's
// mutable state.
func (w *Watcher) withRemoteState(localPath string, fn func(rs *RemoteState)) {
	w.mu.Lock()
	defer w.mu.Unlock()
	fn(w.state.getRemoteState(localPath))
}

// New creates a new Watcher and returns it along with the trigger channel.
// The statusUpdateCh is signalled whenever the watcher's computed status changes.
func New(cfg *config.AppConfig, statusUpdateCh chan struct{}) (*Watcher, chan QueuedCommand) {
	triggerCh := make(chan QueuedCommand, 64)
	w := &Watcher{
		Cfg:              cfg,
		rcloneExecutable: "rclone",
		state: watcherState{
			commandQueues:      make(map[string][]QueuedCommand),
			activeCommands:     make(map[string]CommandType),
			syncCancels:        make(map[string]context.CancelFunc),
			changedPaths:       make(map[string]bool),
			remoteChangedPaths: make(map[string]bool),
			resolvedPaths:      make(map[string]string),
			remoteStatuses:     make(map[string]RemoteStatus),
			remotes:            make(map[string]*RemoteState),
		},
		TriggerCh:        triggerCh,
		controlCh:        make(chan watcherControl, 32),
		snapshotDoneCh:   make(chan snapshotBuilt, 16),
		statusUpdateCh:   statusUpdateCh,
		markerRetryDelay: MarkerCheckRetryDelay,
	}

	w.commander = &defaultCommander{w: w}
	w.changeNotifySpawner = &defaultChangeNotifySpawner{w: w}
	w.remoteChangeCh = make(chan string, 256)
	w.notifier = &defaultNotifier{cb: nil}
	w.historyProvider = &defaultHistoryProvider{}
	w.lsjsonCache = &defaultLsjsonCache{}
	w.mu.Lock()
	w.publishSnapshotLocked()
	w.mu.Unlock()

	return w, triggerCh
}

// IsRunning reports whether the watcher event loop is active.
func (w *Watcher) IsRunning() bool {
	return w.loadSnapshot().running
}

func (w *Watcher) SetOnSyncSuccess(cb func(localPath, remotePath string)) {
	w.mu.Lock()
	defer w.mu.Unlock()
	w.onSyncSuccess = cb
}

func (w *Watcher) SetSyncLocker(locker SyncLocker) {
	w.mu.Lock()
	defer w.mu.Unlock()
	w.syncLocker = locker
}

func (w *Watcher) SetPaused(localPath string, paused bool) {
	if w.sendControl(watcherControl{kind: watcherControlPause, localPath: localPath, paused: paused}) {
		return
	}
	w.applyPause(localPath, paused)
}

// TriggerSync enqueues a non-blocking bisync command for the given remote.
func (w *Watcher) TriggerSync(localPath string) {
	w.queueTrigger(QueuedCommand{
		CmdType:   CmdBisync,
		LocalPath: localPath,
	})
}

func (w *Watcher) TriggerPeerSync(localPath string) {
	w.queueTrigger(QueuedCommand{
		CmdType:    CmdBisync,
		LocalPath:  localPath,
		RemotePath: remotePath(w.Cfg, localPath),
		Force:      true,
		FromPeer:   true,
	})
}

func (w *Watcher) TriggerInitialResync(localPath string) {
	w.queueTrigger(QueuedCommand{
		CmdType:    CmdBisync,
		LocalPath:  localPath,
		RemotePath: remotePath(w.Cfg, localPath),
		Force:      true,
		Resync:     true,
	})
}

func remotePath(cfg *config.AppConfig, localPath string) string {
	if r := configForPath(cfg, localPath); r != nil {
		return r.RemotePath
	}
	return ""
}

// SetMarkerFile stores a runtime marker file name override.
func (w *Watcher) SetMarkerFile(localPath, markerName string) {
	if w.sendControl(watcherControl{kind: watcherControlSetMarker, localPath: localPath, markerName: markerName}) {
		return
	}
	w.applySetMarker(localPath, markerName)
}

// GetMarkerFile retrieves the effective marker file name, falling back to a deterministic hash.
func (w *Watcher) GetMarkerFile(localPath string) *string {
	if name, ok := w.loadSnapshot().markerOverrides[localPath]; ok {
		return &name
	}

	remote, found := lo.Find(w.Cfg.RcloneWatcher.Remotes, func(r config.RcloneRemoteConfig) bool {
		return r.LocalPath == localPath
	})
	if !found {
		return nil
	}
	if remote.MarkerFile != nil {
		return remote.MarkerFile
	}
	name := config.MarkerFileName(localPath)
	return &name
}

func (w *Watcher) ActiveBisyncCount() int {
	return w.loadSnapshot().activeBisyncs
}

// CancelSyncByRemote cancels the in-flight bisync targeting the specified remote path.
func (w *Watcher) CancelSyncByRemote(remotePath string) {
	w.mu.RLock()
	normTarget := strings.TrimRight(strings.TrimSpace(remotePath), "/")
	targetPath, found := lo.FindKeyBy(w.state.syncCancels, func(localPath string, _ context.CancelFunc) bool {
		r := configForPath(w.Cfg, localPath)
		return r != nil && strings.TrimRight(strings.TrimSpace(r.RemotePath), "/") == normTarget
	})
	cancel := w.state.syncCancels[targetPath]
	w.mu.RUnlock()

	if found && cancel != nil {
		slog.Warn("Canceling in-flight bisync due to LAN lock loss", "remote", remotePath, "local", targetPath)
		cancel()
	}
}

// ForceStopSync cancels and removes the active sync for localPath.
func (w *Watcher) Run(ctx context.Context, triggerCh <-chan QueuedCommand) {
	cfg := w.Cfg
	if !cfg.RcloneWatcher.Enabled {
		slog.Info("Rclone Watcher disabled in config")
		<-ctx.Done()
		return
	}
	for i := range cfg.RcloneWatcher.Remotes {
		remote := &cfg.RcloneWatcher.Remotes[i]
		if !IsRemoteEnabled(remote) || !remote.FileHistory.Enabled {
			continue
		}
		if err := history.NewStore(remote.LocalPath, remote.FileHistory.Directory).Ensure(); err != nil {
			slog.Error("Could not create file history directory; history-enabled syncs will fail closed", "root", remote.LocalPath, "directory", remote.FileHistory.Directory, "error", err)
		}
	}

	w.mu.Lock()
	w.state.running = true

	// Pre-calculate canonicalized paths and paused/error state
	for i := range cfg.RcloneWatcher.Remotes {
		remote := &cfg.RcloneWatcher.Remotes[i]
		resolved, err := filepath.EvalSymlinks(remote.LocalPath)
		if err != nil {
			resolved = remote.LocalPath
		}
		if remote.FileHistory.Enabled {
			store := history.NewStore(remote.LocalPath, remote.FileHistory.Directory)
			directories, err := store.ExcludedDirectories()
			if err != nil {
				slog.Error("Could not resolve file history exclusions", "root", remote.LocalPath, "error", err)
				directories = []string{history.DirectoryName}
			}
			for _, directory := range directories {
				remote.WatcherExcludePrefixes = append(remote.WatcherExcludePrefixes,
					filepath.Join(resolved, filepath.FromSlash(directory)))
			}
		}
		w.state.resolvedPaths[remote.LocalPath] = resolved

		pathID := config.GetPathID(remote.LocalPath)
		rs := w.state.getRemoteState(remote.LocalPath)

		st := w.ReadDiskState(pathID)

		rs.IsPaused = st.IsDisabled
		rs.applyDiskState(st)
		rs.SyncHistory = w.historyProvider.GetHistory(remote.LocalPath)
	}

	// Restore persisted Dolphin state.
	if conflicts := config.LoadDolphinConflicts(); conflicts != nil {
		for path, c := range conflicts {
			w.state.getRemoteState(path).DuplicateFiles = c
		}
	}
	if pending := loadDolphinPendingState(config.DolphinPendingStatePath(cfg.StatusDir)); pending != nil {
		for path, paths := range pending {
			w.restorePendingPathsLocked(path, paths)
		}
	}

	w.recalculateAllStatuses()
	w.publishSnapshotLocked()
	w.mu.Unlock()
	if err := w.exportDolphinRoots(); err != nil {
		slog.Warn("Failed to export dolphin roots", "error", err)
	}
	if err := w.exportDolphinPendingState(); err != nil {
		slog.Warn("Failed to export dolphin pending state", "error", err)
	}

	if err := os.MkdirAll(cfg.StatusDir, 0o750); err != nil {
		slog.Warn("Failed to create status directory", "path", cfg.StatusDir, "error", err)
	}
	w.loadLsjsonCacheFromDisk()
	w.performConfigBackupCheck()

	// Buffer must accommodate all flushed remotes to avoid deadlocking during shutdown.
	syncDoneBuffer := len(cfg.RcloneWatcher.Remotes) + 16
	syncDoneCh := make(chan syncDone, syncDoneBuffer)
	aboutDoneCh := make(chan aboutDone, 16)
	lsjsonDoneCh := make(chan lsjsonDone, 16)
	fileChangeCh := make(chan string, 10000)
	cronCh := make(chan watcherCronEvent, 8)

	fsWatcher := w.startFileWatching(ctx, fileChangeCh)
	if fsWatcher != nil {
		defer func() {
			if closeErr := fsWatcher.Close(); closeErr != nil {
				slog.Warn("Failed to close fsnotify watcher", "error", closeErr)
			}
		}()
	}

	debounce := omnitray.NewDebounce(cfg.RcloneWatcher.DebounceInterval, 0)
	defer debounce.Stop()
	remoteDebounce := omnitray.NewDebounce(RemoteChangeDebounceQuiet, RemoteChangeDebounceMaxWait)
	defer remoteDebounce.Stop()

	// Cloud change notification listeners: one persistent rclone subprocess per
	// opted-in remote. They are cancelled with the watcher context.
	changeNotifyCtx, changeNotifyCancel := context.WithCancel(ctx)
	w.changeNotifyMu.Lock()
	w.changeNotifyRootCtx = ctx
	w.changeNotifyCancel = changeNotifyCancel
	w.changeNotifyMu.Unlock()
	w.startChangeNotifyWorkers(changeNotifyCtx)
	defer changeNotifyCancel()

	w.startCronEmitter(ctx, cronCh)

	// Initial about + staggered bisync on startup.
	// Skips remotes whose bisync PID file points to a still-running process
	// (left by the previous instance); the periodic ticker will catch them once
	// that process exits.
	for i := range cfg.RcloneWatcher.Remotes {
		remote := &cfg.RcloneWatcher.Remotes[i]
		if IsRemoteEnabled(remote) {
			// Non-blocking: this runs before the event loop starts draining
			// TriggerCh, so a blocking send could deadlock startup when there
			// are more remotes than the channel buffer holds.
			w.queueTrigger(ForRemote(CmdAbout, remote))
		}
	}
	go func() {
		first := true
		for i := range cfg.RcloneWatcher.Remotes {
			remote := &cfg.RcloneWatcher.Remotes[i]
			if ctx.Err() != nil {
				return
			}
			if !IsRemoteEnabled(remote) {
				continue
			}
			if hasLiveBisync(cfg.StatusDir, remote.LocalPath) {
				slog.Debug("Bisync from previous instance still running — deferring initial sync",
					"path", remote.LocalPath)
				continue
			}
			if !first {
				if !omnitray.SleepContext(ctx, StartupBisyncStagger) {
					return
				}
			}
			first = false
			if !omnitray.SendOrDone(ctx, w.TriggerCh, ForRemote(CmdBisync, remote)) {
				return
			}
		}
	}()

	slog.Info("Rclone Watcher started")
	w.emitStatusUpdate()

	for {
		select {
		case <-ctx.Done():
			slog.Info("Rclone Watcher shutting down gracefully...")
			var flushPaths []string
			w.mu.Lock()
			w.state.running = false
			// Flush any pending debounced changes by immediately starting their bisync before shutdown
			for p := range w.state.remoteChangedPaths {
				w.state.changedPaths[p] = true
			}
			for p := range w.state.changedPaths {
				if rCfg := configForPath(w.Cfg, p); rCfg != nil {
					rootRemote := config.GetRootRemote(rCfg.RemotePath)
					if _, busy := w.state.activeCommands[rootRemote]; !busy {
						w.state.activeCommands[rootRemote] = CmdBisync
						flushPaths = append(flushPaths, p)
					}
				}
			}
			w.state.changedPaths = make(map[string]bool)
			w.state.remoteChangedPaths = make(map[string]bool)
			w.state.commandQueues = make(map[string][]QueuedCommand)
			w.publishSnapshotLocked()
			w.mu.Unlock()

			w.changeNotifyMu.Lock()
			if w.changeNotifyCancel != nil {
				w.changeNotifyCancel()
			}
			w.changeNotifyMu.Unlock()

			for _, p := range flushPaths {
				w.startSyncWithOptions(p, true, false, false, true, false, false, syncDoneCh)
			}

			w.mu.RLock()
			activeCount := len(w.state.syncCancels)
			// Name what the stop is waiting for: a slow cloud bisync can keep
			// the unit stopping for minutes, and the tray/steps above do not
			// say which remote is still running.
			activePaths := make([]string, 0, activeCount)
			for path := range w.state.syncCancels {
				activePaths = append(activePaths, path)
			}
			w.mu.RUnlock()
			sort.Strings(activePaths)

			if activeCount > 0 {
				slog.Info("Waiting for active bisyncs to finish", "count", activeCount, "paths", activePaths)
				deadline := time.After(GracefulShutdownTimeout)
			shutdownLoop:
				for {
					w.mu.RLock()
					remaining := len(w.state.syncCancels)
					w.mu.RUnlock()
					if remaining == 0 {
						break
					}
					select {
					case result := <-syncDoneCh:
						w.onSyncFinished(result, syncDoneCh, aboutDoneCh, lsjsonDoneCh)
					case result := <-w.snapshotDoneCh:
						w.onSnapshotBuilt(result)
					case <-aboutDoneCh:
						// Drain pending about results during shutdown to prevent goroutine leaks
					case <-lsjsonDoneCh:
						// Drain pending lsjson results during shutdown to prevent goroutine leaks
					case <-deadline:
						slog.Warn("Shutdown timeout — active bisyncs will complete in the background", "count", remaining)
						w.mu.Lock()
						w.state.syncCancels = make(map[string]context.CancelFunc)
						w.publishSnapshotLocked()
						w.mu.Unlock()
						break shutdownLoop
					case <-time.After(250 * time.Millisecond):
					}
				}
			}
			validateAndRepairConfigOnShutdown(w.Cfg)
			slog.Info("Rclone Watcher shutdown complete")
			return

		case <-debounce.C():
			debounce.Reset()
			w.onDebounceTimeout()

		case <-remoteDebounce.C():
			remoteDebounce.Reset()
			w.onRemoteDebounceTimeout()

		case event := <-cronCh:
			switch event {
			case watcherCronSelfHeal:
				w.onSelfHealTimeout()
			case watcherCronAbout:
				w.triggerCmdForAll(CmdAbout)
			case watcherCronLsjson:
				w.triggerCmdForAll(CmdLsjson)
			}

		case path := <-fileChangeCh:
			w.onFileChanged(path)
			debounce.Trigger(time.Now())

		case localPath := <-w.remoteChangeCh:
			if w.onRemoteChangeDetected(localPath) {
				remoteDebounce.Trigger(time.Now())
			}

		case cmd := <-triggerCh:
			if remoteCfg := configForPath(w.Cfg, cmd.LocalPath); remoteCfg != nil {
				if cmd.RemotePath == "" {
					cmd.RemotePath = remoteCfg.RemotePath
				}
			}
			w.enqueueCommand(cmd, syncDoneCh, aboutDoneCh, lsjsonDoneCh)

		case control := <-w.controlCh:
			w.handleControl(control)

		case result := <-syncDoneCh:
			w.onSyncFinished(result, syncDoneCh, aboutDoneCh, lsjsonDoneCh)

		case result := <-w.snapshotDoneCh:
			w.onSnapshotBuilt(result)

		case result := <-aboutDoneCh:
			w.onAboutFinished(result, syncDoneCh, aboutDoneCh, lsjsonDoneCh)

		case result := <-lsjsonDoneCh:
			w.onLsjsonFinished(result, syncDoneCh, aboutDoneCh, lsjsonDoneCh)
		}
	}
}

func (w *Watcher) ForceStopSync(localPath string) {
	if w.sendControl(watcherControl{kind: watcherControlForceStop, localPath: localPath}) {
		return
	}
	w.applyForceStop(localPath)
}

// FixLock disables a lock file for a remote.
func (w *Watcher) FixLock(localPath string) {
	if w.sendControl(watcherControl{kind: watcherControlFixLock, localPath: localPath}) {
		return
	}
	w.applyFixLock(localPath)
}

func (w *Watcher) GetLatestFiles(localPath string) []types.FileChange {
	return cloneFileChanges(w.loadSnapshot().latestFiles[localPath])
}

func (w *Watcher) GetDuplicates(localPath string) []string {
	return cloneStrings(w.loadSnapshot().duplicates[localPath])
}

// lsjsonArgs returns the rclone lsjson arguments shared by the watcher and the
// terminal command so both always show the same remote snapshot.
func (w *Watcher) lsjsonArgs(remoteCfg *config.RcloneRemoteConfig) []string {
	configPath := w.rcloneConfigPath(remoteCfg.LocalPath)

	args := []string{
		rcloneFlagConfig, configPath,
		rcloneCmdLsjson, remoteCfg.RemotePath,
		rcloneFlagRecursive, "--files-only",
		"--max-age", "7d",
	}
	args = append(args, filterExcludeArgs(w.Cfg.RcloneWatcher.CommonArgs)...)
	args = append(args, filterExcludeArgs(remoteCfg.ExtraArgs)...)
	return args
}

func (w *Watcher) GetLsjsonCommand(localPath string) string {
	remoteCfg := configForPath(w.Cfg, localPath)
	if remoteCfg == nil {
		return ""
	}
	args := append([]string{w.rcloneExecutable}, w.lsjsonArgs(remoteCfg)...)
	return shellJoin(args)
}

func (w *Watcher) GetAboutCommand(localPath string) string {
	remoteCfg := configForPath(w.Cfg, localPath)
	if remoteCfg == nil {
		return ""
	}
	configPath := w.rcloneConfigPath(localPath)
	args := []string{
		w.rcloneExecutable,
		rcloneFlagConfig, configPath,
		rcloneCmdAbout, remoteCfg.RemotePath,
	}
	return shellJoin(args)
}

func hasLiveBisync(statusDir, localPath string) bool {
	if statusDir == "" {
		return false
	}
	pathID := config.GetPathID(localPath)
	stateFile := filepath.Join(statusDir, pathID+".json")
	var st RemoteDiskState
	if err := omnitray.ReadJSONFile(stateFile, &st); err != nil || st.PID <= 0 {
		return false
	}
	if !processIsAlive(st.PID) {
		st.PID = 0
		_ = omnitray.WriteJSONFile(stateFile, st, 0o644)
		return false
	}
	return true
}
