// Spawns and manages rclone change-notify workers.

package watcher

import (
	"context"
	"log/slog"
	"strconv"
	"time"

	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/config"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/history"
)

// changeNotifySpawner runs one `rclone test changenotify` process to completion
// and reports every change line through onLine. It returns the captured output
// so the caller can classify the exit (auth failure, throttling, ...).
type changeNotifySpawner interface {
	Run(ctx context.Context, remote *config.RcloneRemoteConfig, interval time.Duration, onLine func(string)) (string, int, error)
}

type defaultChangeNotifySpawner struct{ w *Watcher }

func (s *defaultChangeNotifySpawner) Run(ctx context.Context, remote *config.RcloneRemoteConfig, interval time.Duration, onLine func(string)) (string, int, error) {
	// Each remote has its own config file: a single shared rclone.conf would let
	// concurrent token refreshes race and truncate each other's writes.
	configPath := s.w.rcloneConfigPath(remote.LocalPath)
	args := []string{
		rcloneFlagConfig, configPath,
		rcloneCmdTest, rcloneCmdChangeNotify, remote.RemotePath,
		"--poll-interval", interval.String(),
	}
	return s.w.commander.RunRclone(ctx, s.w.rcloneExecutable, args, ExecutionOptions{
		MaxOutputBuffer: MaxOutputBuffer,
		// rclone logs the change lines to stderr.
		OnErrorLine: onLine,
	})
}

// changeNotifyWorker keeps one cloud change listener alive for a remote,
// restarting it with exponential backoff when it dies unexpectedly.
type changeNotifyWorker struct {
	localPath string
	remote    *config.RcloneRemoteConfig
	interval  time.Duration
	spawner   changeNotifySpawner

	// onEvent reports a changed path detected in the cloud for localPath.
	onEvent func(localPath, relativePath string)
	// onAuthError reports an unrecoverable OAuth failure for localPath.
	onAuthError func(localPath string)

	initialBackoff   time.Duration
	maxBackoff       time.Duration
	rateLimitBackoff time.Duration
	stableRun        time.Duration
}

func (w *Watcher) newChangeNotifyWorker(remote *config.RcloneRemoteConfig, interval time.Duration) *changeNotifyWorker {
	return &changeNotifyWorker{
		localPath:        remote.LocalPath,
		remote:           remote,
		interval:         interval,
		spawner:          w.changeNotifySpawner,
		onEvent:          w.reportRemoteChange,
		onAuthError:      w.markChangeNotifyAuthError,
		initialBackoff:   ChangeNotifyInitialBackoff,
		maxBackoff:       ChangeNotifyMaxBackoff,
		rateLimitBackoff: ChangeNotifyRateLimitBackoff,
		stableRun:        ChangeNotifyStableRun,
	}
}

// startChangeNotifyWorkers launches one listener per opted-in remote on this
// host. ctx cancellation terminates every listener with the watcher.
func (w *Watcher) startChangeNotifyWorkers(ctx context.Context) {
	if w.changeNotifySpawner == nil {
		return
	}
	for _, remote := range enabledRemotes(w.Cfg.RcloneWatcher.Remotes) {
		if !remote.ChangeNotify {
			continue
		}
		interval := w.Cfg.RcloneWatcher.ChangeNotifyPollInterval
		if remote.ChangeNotifyPollInterval > 0 {
			interval = remote.ChangeNotifyPollInterval
		}
		if interval < config.MinChangeNotifyPollInterval {
			interval = config.MinChangeNotifyPollInterval
		}
		slog.Debug("Starting remote change listener",
			"path", remote.LocalPath, "remote", remote.RemotePath, "poll_interval", interval)
		go w.newChangeNotifyWorker(remote, interval).run(ctx)
	}
}

// RestartRemoteChangeListeners cancels and respawns every change listener.
// Sockets are usually dead after a suspend, so the sleep/resume detector calls
// this instead of waiting for the restart backoff.
func (w *Watcher) RestartRemoteChangeListeners() {
	w.changeNotifyMu.Lock()
	defer w.changeNotifyMu.Unlock()

	if w.changeNotifyRootCtx == nil || w.changeNotifyRootCtx.Err() != nil {
		return
	}
	if w.changeNotifyCancel != nil {
		w.changeNotifyCancel()
	}
	ctx, cancel := context.WithCancel(w.changeNotifyRootCtx)
	w.changeNotifyCancel = cancel
	w.startChangeNotifyWorkers(ctx)
}

func (cw *changeNotifyWorker) run(ctx context.Context) {
	backoff := cw.initialBackoff
	for {
		if ctx.Err() != nil {
			return
		}
		started := time.Now()
		output, exitCode, err := cw.spawner.Run(ctx, cw.remote, cw.interval, func(line string) {
			path, ok := parseChangeNotifyLine(line)
			if !ok {
				return
			}
			slog.Debug("Remote change notification", "path", cw.localPath, "changed", path)
			cw.onEvent(cw.localPath, path)
		})
		if ctx.Err() != nil {
			return
		}

		if changeNotifyAuthErrorRE.MatchString(output) {
			slog.Warn("Remote change listener stopped: authentication failure",
				"path", cw.localPath, "exit_code", exitCode, "error", err)
			cw.onAuthError(cw.localPath)
			return
		}
		if changeNotifyUnsupportedRE.MatchString(output) {
			slog.Info("Backend does not support cloud change notifications; listener disabled",
				"path", cw.localPath, "remote", cw.remote.RemotePath)
			return
		}

		if time.Since(started) >= cw.stableRun {
			backoff = cw.initialBackoff
		}
		wait := backoff
		if changeNotifyRateLimitRE.MatchString(output) {
			wait = max(wait, cw.rateLimitBackoff)
		}
		slog.Warn("Remote change listener exited; restarting",
			"path", cw.localPath, "exit_code", exitCode, "error", err, "wait", wait)
		backoff = min(backoff*2, cw.maxBackoff)
		if !omnitray.SleepContext(ctx, wait) {
			return
		}
	}
}

// parseChangeNotifyLine extracts the changed remote path from a
// `rclone test changenotify` log line, e.g.
// `2026/11/05 12:00:00 NOTICE: "dir/file.txt": object`.
func parseChangeNotifyLine(line string) (string, bool) {
	match := changeNotifyLineRE.FindStringSubmatch(line)
	if len(match) < 2 {
		return "", false
	}
	path, err := strconv.Unquote(match[1])
	if err != nil {
		return "", false
	}
	return path, path != ""
}

// reportRemoteChange hands a detected change to the event loop, which debounces
// bursts before dispatching a bisync.
func (w *Watcher) reportRemoteChange(localPath, relativePath string) {
	if !w.IsRunning() {
		return
	}
	if remote := configForPath(w.Cfg, localPath); remote != nil && remote.FileHistory.Enabled {
		store := history.NewStore(remote.LocalPath, remote.FileHistory.Directory)
		if store.ValidateRelativePath(relativePath) == nil {
			if err := store.MarkPendingRemoteChange(relativePath); err != nil {
				slog.Warn("Could not persist Box change for history capture", "root", localPath, "file", relativePath, "error", err)
			}
		}
	}
	w.mu.Lock()
	w.markRemoteHistoryPathLocked(localPath, relativePath)
	w.mu.Unlock()
	if !omnitray.TrySend(w.remoteChangeCh, localPath) {
		slog.Warn("Remote change channel full; notification dropped", "path", localPath)
	}
}

func (w *Watcher) markChangeNotifyAuthError(localPath string) {
	w.withRemoteState(localPath, func(rs *RemoteState) { rs.ChangeNotifyAuthError = true })
	w.notifier.Notify(
		"MyToolbox",
		config.GetDisplayName(localPath)+": cloud change listener stopped (run the reconnect command)",
		2,
	)
	w.emitStatusUpdate()
}

// onRemoteChangeDetected records a cloud change and reports whether the remote
// debounce should be armed. A provider notification can describe a peer edit
// even immediately after our own sync. Coalesce that burst into one check.
func (w *Watcher) onRemoteChangeDetected(localPath string) bool {
	w.mu.Lock()
	defer w.mu.Unlock()

	rs := w.state.getRemoteState(localPath)
	if rs.IsPaused {
		return false
	}
	if w.state.remoteChangedPaths == nil {
		w.state.remoteChangedPaths = make(map[string]bool)
	}
	if w.state.remoteChangedPaths[localPath] {
		return false
	}
	w.state.remoteChangedPaths[localPath] = true
	slog.Debug("Remote change detected; scheduling bisync", "path", localPath)
	return true
}

// onRemoteDebounceTimeout dispatches one bisync per remote that saw cloud
// changes during the debounce window.
func (w *Watcher) onRemoteDebounceTimeout() {
	w.mu.Lock()
	paths := make([]string, 0, len(w.state.remoteChangedPaths))
	for path := range w.state.remoteChangedPaths {
		paths = append(paths, path)
	}
	w.state.remoteChangedPaths = make(map[string]bool)
	w.mu.Unlock()

	for _, path := range paths {
		slog.Debug("Remote change debounce fired: triggering bisync", "path", path)
		cmd := QueuedCommand{
			CmdType:          CmdBisync,
			LocalPath:        path,
			RemotePath:       remotePath(w.Cfg, path),
			FromRemoteNotify: true,
		}
		if !w.queueTrigger(cmd) {
			slog.Warn("Trigger channel full; remote change notification dropped", "path", path)
		}
	}
}
