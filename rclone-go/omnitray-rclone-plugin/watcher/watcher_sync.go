// Runs rclone bisync cycles and handles exit codes.

package watcher

import (
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"log/slog"
	"os"
	"path/filepath"
	"slices"
	"strings"
	"time"

	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/config"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/history"
	"github.com/samber/lo"
)

// Each enabled remote owns its timer. If another sync ran recently, wake at
// the remaining interval so a busy remote does not miss an entire cycle.
func (w *Watcher) runPeriodicSync(ctx context.Context, remote *config.RcloneRemoteConfig) {
	interval := remote.PeriodicInterval(w.Cfg.RcloneWatcher.PeriodicSyncInterval)
	if interval <= 0 {
		return
	}
	delay := interval
	for omnitray.SleepContext(ctx, delay) {
		delay = w.onPeriodicSync(remote, interval)
	}
}

func (w *Watcher) onPeriodicSync(remote *config.RcloneRemoteConfig, interval time.Duration) time.Duration {
	if remote.Overrides.PeriodicSyncInterval != nil {
		w.mu.RLock()
		var lastAttempt time.Time
		if rs := w.state.peekRemoteState(remote.LocalPath); rs != nil {
			lastAttempt = rs.LastAttemptTime
		}
		w.mu.RUnlock()
		if remaining := interval - time.Since(lastAttempt); remaining > 5*time.Second {
			return remaining
		}
	}
	w.queueTrigger(ForRemote(CmdBisync, remote))
	return interval
}

func (w *Watcher) triggerCmdForAll(cmdType CommandType) {
	for _, remote := range enabledRemotes(w.Cfg.RcloneWatcher.Remotes) {
		if !omnitray.TrySend(w.TriggerCh, ForRemote(cmdType, remote)) {
			slog.Warn("Failed to queue command, channel full", "cmd", cmdType, "remote", remote.LocalPath)
		}
	}
}

func (w *Watcher) onSelfHealTimeout() {
	w.mu.RLock()
	defer w.mu.RUnlock()

	now := time.Now().UTC()
	for _, remote := range enabledRemotes(w.Cfg.RcloneWatcher.Remotes) {
		localPath := remote.LocalPath
		rootRemote := config.GetRootRemote(remote.RemotePath)

		if _, ok := w.state.activeCommands[rootRemote]; ok {
			continue
		}
		rs := w.state.peekRemoteState(localPath)
		if rs == nil || rs.IsPaused {
			continue
		}

		effectiveInterval := remote.PeriodicInterval(w.Cfg.RcloneWatcher.PeriodicSyncInterval)

		// Prevent triggering self-heal too frequently (limit to half of the interval)
		if !rs.LastAttemptTime.IsZero() {
			if now.Sub(rs.LastAttemptTime) < effectiveInterval/2 {
				continue
			}
		}

		needsHeal := false
		// Trigger self-heal if no successful sync has run for twice the periodic interval
		healThreshold := effectiveInterval * 2

		if !rs.LastOKSyncTime.IsZero() {
			needsHeal = now.Sub(rs.LastOKSyncTime) >= healThreshold
		} else if !rs.LastAttemptTime.IsZero() {
			needsHeal = now.Sub(rs.LastAttemptTime) >= healThreshold
		}

		if needsHeal {
			select {
			case w.TriggerCh <- QueuedCommand{
				CmdType:    CmdBisync,
				LocalPath:  localPath,
				RemotePath: remote.RemotePath,
				Force:      true,
			}:
			default:
				slog.Warn("Trigger channel full; self-heal sync skipped", "remote", localPath)
			}
		}
	}
}

func (w *Watcher) startSync(localPath string, force, resync, fromWatcher bool, syncDoneCh chan syncDone) {
	w.startSyncWithOptions(localPath, force, resync, false, fromWatcher, false, false, syncDoneCh)
}

func (w *Watcher) startSyncWithOptions(localPath string, _ bool, resync, bypassMaxDelete, fromWatcher, fromPeer, fromRemoteNotify bool, syncDoneCh chan syncDone) {
	remoteCfg := configForPath(w.Cfg, localPath)
	if remoteCfg == nil {
		return
	}
	rootRemote := config.GetRootRemote(remoteCfg.RemotePath)

	w.mu.RLock()
	var paused bool
	var pendingCount int
	if rs := w.state.peekRemoteState(localPath); rs != nil {
		paused = rs.IsPaused
		pendingCount = len(rs.PendingPaths)
	}
	w.mu.RUnlock()

	if paused {
		syncDoneCh <- syncDone{
			localPath: localPath, rootRemote: rootRemote,
			exitCode: -1, output: "Skipped (disabled)", skipped: true,
			fromWatcher: fromWatcher, fromPeer: fromPeer, fromRemoteNotify: fromRemoteNotify,
		}
		return
	}

	nowLocal := time.Now()
	w.mutateDiskState(localPath, func(st *RemoteDiskState) { st.MaxDeleteExceeded = false })

	configPath := w.rcloneConfigPath(localPath)
	args := buildBisyncArgs(configPath, w.Cfg.RcloneWatcher.CommonArgs, remoteCfg, pendingCount, resync, bypassMaxDelete)

	cancelCtx, cancel := context.WithCancel(context.Background())
	w.mu.Lock()
	w.state.syncCancels[localPath] = cancel
	w.publishSnapshotLocked()
	w.mu.Unlock()

	markerFile := w.GetMarkerFile(localPath)
	exe := w.rcloneExecutable
	finalArgs := args

	w.mu.RLock()
	locker := w.syncLocker
	w.mu.RUnlock()

	if locker != nil {
		w.mutateDiskState(localPath, func(st *RemoteDiskState) { st.State = DiskStateWaiting })
		w.emitStatusUpdate()
	} else {
		w.mutateDiskState(localPath, func(st *RemoteDiskState) {
			st.State = DiskStateSyncing
			st.SyncStartTime = &nowLocal
		})
		w.withRemoteState(localPath, func(rs *RemoteState) {
			rs.SyncStartTime = nowLocal
			w.beginPendingSyncLocked(localPath)
		})
		w.emitStatusUpdate()
	}

	go func() {
		result := syncDone{
			localPath: localPath, rootRemote: rootRemote, exitCode: -1,
			fromWatcher: fromWatcher, fromPeer: fromPeer, fromRemoteNotify: fromRemoteNotify,
		}
		var capturedRecoveryPaths []string
		var capturedRemoteChangePaths map[string]uint64
		// Release the lease before the event loop can dispatch the next sync.
		defer func() { syncDoneCh <- result }()
		defer cancel()

		if remoteCfg.FileHistory.Enabled {
			release, err := history.Lock(cancelCtx, localPath)
			if err != nil {
				result.output = "Canceled while waiting for local history lock"
				result.canceled = true
				return
			}
			defer release()
		}

		if locker != nil {
			slog.Debug("Waiting for distributed LAN sync lock", "remote", remoteCfg.RemotePath)
			if err := locker.AcquireLock(cancelCtx, remoteCfg.RemotePath, cancel); err != nil {
				slog.Warn("Canceled or failed to acquire LAN sync lock", "remote", remoteCfg.RemotePath, "error", err)
				result.output = "Canceled while waiting for LAN lock"
				result.canceled = true
				return
			}
			defer func() {
				cancel()
				locker.ReleaseLock(remoteCfg.RemotePath)
			}()

			syncStartTime := time.Now()
			w.mutateDiskState(localPath, func(st *RemoteDiskState) {
				st.State = DiskStateSyncing
				st.SyncStartTime = &syncStartTime
			})
			w.withRemoteState(localPath, func(rs *RemoteState) {
				rs.SyncStartTime = syncStartTime
				w.beginPendingSyncLocked(localPath)
			})
			w.emitStatusUpdate()
		}

		if markerFile == nil {
			slog.Warn("No marker file configured, aborting bisync", "path", localPath)
			result.output = "No marker file configured (run Connect to initialise one)"
			result.markerMissing = true
			return
		}
		markerName := *markerFile

		localMarker := filepath.Join(localPath, markerName)
		info, err := os.Stat(localMarker)
		if err != nil {
			result.output = fmt.Sprintf("Marker file %s could not be checked: %v", localMarker, err)
			result.markerMissing = os.IsNotExist(err)
			return
		}
		if !info.Mode().IsRegular() {
			result.output = fmt.Sprintf("Marker file %s must be a regular file", localMarker)
			result.markerMissing = true
			return
		}

		// Use lsjson --stat to check a single file on the remote.
		remoteMarkerPath := config.RemoteMarkerPath(remoteCfg.RemotePath, markerName)
		out, exitCode, err := w.checkRemoteMarkerWithRetries(cancelCtx, exe, configPath, remoteMarkerPath)

		// A non-zero exit is a failed check even when rclone printed a diagnostic
		// to stderr and the commander returned a nil error.
		if err != nil || exitCode != 0 || strings.TrimSpace(out) == "null" || strings.TrimSpace(out) == "" {
			if errors.Is(err, context.DeadlineExceeded) {
				slog.Warn("Marker file check timed out after retries", "path", remoteMarkerPath, "error", err)
				result.exitCode = 5
				result.output = fmt.Sprintf("Remote failure: marker file check timed out after %d retries", MarkerCheckMaxRetries)
				return
			}
			if errors.Is(err, context.Canceled) {
				result.output = "Marker file check canceled"
				result.canceled = true
				return
			}

			syncRes := ClassifySyncResult(exitCode, out)
			if syncRes == SyncNetworkError || syncRes == SyncAuthError || syncRes == SyncLimitsExceeded || !markerCheckReportsMissing(out, exitCode) {
				slog.Warn("Marker file check failed due to remote error", "path", remoteMarkerPath, "error", err, "output", out)
				if exitCode != 0 && exitCode != 9 {
					result.exitCode = exitCode
				}
				result.output = out
				return
			}

			slog.Warn("Marker file missing on remote", "path", remoteMarkerPath, "error", err, "output", out)
			result.output = fmt.Sprintf("Marker file %s is required to exist (check output: %s)", remoteMarkerPath, out)
			result.markerMissing = true
			return
		}

		// A bucket backend can successfully stat a missing key as a directory.
		// Only an explicit file result permits bisync to run.
		var stat struct{ IsDir *bool }
		if err := json.Unmarshal([]byte(out), &stat); err != nil || stat.IsDir == nil {
			result.output = fmt.Sprintf("Invalid lsjson --stat response for marker %s: %s", remoteMarkerPath, out)
			return
		}
		if *stat.IsDir {
			result.output = fmt.Sprintf("Marker file %s is required, stat returned a directory", remoteMarkerPath)
			result.markerMissing = true
			return
		}
		if remoteCfg.FileHistory.Enabled {
			var err error
			capturedRecoveryPaths, capturedRemoteChangePaths, err = w.captureHistoryBeforeSync(cancelCtx, remoteCfg, configPath, exe)
			if err != nil {
				if cancelCtx.Err() != nil {
					result.output = "History capture canceled"
					result.canceled = true
					return
				}
				result.output = fmt.Sprintf("File history capture failed; bisync was not started: %v", err)
				result.exitCode = 1
				result.historyFailed = true
				return
			}
		}

		var logFilePath string
		if w.Cfg.LogDir != "" {
			logFilePath = config.RcloneLogPath(w.Cfg.LogDir, localPath)
		}

		opts := ExecutionOptions{
			MaxOutputBuffer: MaxOutputBuffer,
			LogFilePath:     logFilePath,
			OnStart: func(pid int) {
				w.mutateDiskState(localPath, func(st *RemoteDiskState) { st.PID = pid })
			},
		}

		result.output, result.exitCode, err = w.commander.RunRclone(cancelCtx, exe, finalArgs, opts)
		result.canceled = errors.Is(err, context.Canceled) || cancelCtx.Err() != nil
		if err == nil && !result.canceled && (result.exitCode == 0 || result.exitCode == 9) {
			store := history.NewStore(localPath, remoteCfg.FileHistory.Directory)
			if err := store.AcknowledgePendingSync(capturedRecoveryPaths); err != nil {
				slog.Warn("Bisync succeeded but recovery sync markers could not be cleared", "path", localPath, "error", err)
			}
			if err := store.AcknowledgePendingRemoteChanges(capturedRemoteChangePaths); err != nil {
				slog.Warn("Bisync succeeded but Box change markers could not be cleared", "path", localPath, "error", err)
			}
		}
		// A negative exit without cancellation means the child was killed or never started.
		result.crashed = !result.canceled && (err != nil || result.exitCode < 0)
	}()
}

// markerCheckReportsMissing reports whether lsjson --stat indicates the marker is missing.
func markerCheckReportsMissing(output string, exitCode int) bool {
	trimmed := strings.TrimSpace(output)
	if trimmed == "" {
		// rclone exits 3 (directory not found) or 4 (file not found) when the
		// stat target is absent, and prints nothing on some backends.
		return exitCode == 0 || exitCode == 3 || exitCode == 4 || exitCode == 9
	}
	if strings.EqualFold(trimmed, "null") {
		return true
	}
	lower := strings.ToLower(trimmed)
	return lo.SomeBy([]string{
		"not found",
		"does not exist",
		"doesn't exist",
		"no such file",
		"no such object",
	}, func(phrase string) bool { return strings.Contains(lower, phrase) })
}

func (w *Watcher) checkRemoteMarkerWithRetries(ctx context.Context, exe, configPath, remoteMarkerPath string) (string, int, error) {
	var retries int
	for {
		checkCtx, checkCancel := context.WithTimeout(ctx, 30*time.Second)
		out, exitCode, err := w.commander.RunRclone(checkCtx, exe,
			[]string{rcloneFlagConfig, configPath, rcloneCmdLsjson, "--stat", remoteMarkerPath},
			ExecutionOptions{MaxOutputBuffer: MaxOutputBuffer, StdoutOnlyOnSuccess: true})
		checkCancel()

		if !errors.Is(err, context.DeadlineExceeded) || retries >= MarkerCheckMaxRetries {
			return out, exitCode, err
		}

		if !omnitray.SleepContext(ctx, w.markerRetryDelay) {
			return "", -1, ctx.Err()
		}
		retries++
	}
}

func (w *Watcher) markSyncIdle(localPath string) {
	w.mutateDiskState(localPath, func(st *RemoteDiskState) {
		st.State = DiskStateIdle
		st.SyncStartTime = nil
		st.PID = 0
	})
}

func (w *Watcher) onSyncFinished(result syncDone, syncDoneCh chan syncDone, aboutDoneCh chan aboutDone, lsjsonDoneCh chan lsjsonDone) {
	localPath := result.localPath

	w.mu.Lock()
	delete(w.state.syncCancels, localPath)
	rs := w.state.getRemoteState(localPath)
	rs.SyncStartTime = time.Time{}
	rs.LastAttemptTime = time.Now().UTC()
	w.mu.Unlock()

	w.mutateDiskState(localPath, func(st *RemoteDiskState) { st.PID = 0 })

	if w.Cfg.LogDir != "" {
		logFile := config.RcloneLogPath(w.Cfg.LogDir, localPath)
		if err := os.MkdirAll(filepath.Dir(logFile), 0o750); err == nil {
			info, statErr := os.Stat(logFile)
			if os.IsNotExist(statErr) || (statErr == nil && info.Size() == 0) {
				_ = os.WriteFile(logFile, []byte(result.output), 0o600)
			}
		}
	}

	parseAndStoreDeletions(localPath, result.output)

	duplicates := parseDuplicates(result.output)
	if len(duplicates) == 0 {
		duplicates = nil
	}
	w.withRemoteState(localPath, func(rs *RemoteState) { rs.DuplicateFiles = duplicates })

	w.withRemoteState(localPath, func(rs *RemoteState) { rs.HasHashWarning = hashWarningRE.MatchString(result.output) })

	source := ""
	if result.fromWatcher {
		source = syncSourceWatcher
	}
	if result.fromRemoteNotify {
		source = syncSourceRemote
	}

	syncSucceeded := false
	switch {
	case result.markerMissing:
		slog.Warn("Marker file missing", "path", localPath, "output", result.output)
		w.historyProvider.LogResult(localPath, SyncMarkerError, source, result.output)
		errorlog := tailErrorLog(result.output)
		now := time.Now().UTC()
		w.mu.Lock()
		rs = w.state.getRemoteState(localPath)
		rs.ConsecutiveErrors++
		errorCount := rs.ConsecutiveErrors
		rs.IsMarkerError = true
		w.mu.Unlock()

		w.mutateDiskState(localPath, func(st *RemoteDiskState) {
			st.State = DiskStateIdle
			st.LastError = &now
			st.ErrorCount = errorCount
			st.ErrorLog = errorlog
			st.IsMarkerError = true
			st.SyncStartTime = nil
			st.PID = 0
		})
	case result.skipped:
		slog.Debug("Sync skipped because the remote is paused", "path", localPath)
		w.markSyncIdle(localPath)
	case result.canceled:
		slog.Debug("Sync canceled before completion", "path", localPath, "reason", result.output)
		w.markSyncIdle(localPath)
	case result.historyFailed:
		slog.Error("File history capture failed; bisync was not started", "path", localPath, "error", result.output)
		w.recordSyncFailure(localPath, result.output, SyncFatalError, source)
	case result.crashed:
		crashDetails := strings.TrimSpace(result.output)
		if crashDetails == "" {
			crashDetails = "Process crashed or killed"
		}
		slog.Warn("Bisync crashed", "path", localPath, "details", crashDetails)
		w.recordSyncFailure(localPath, crashDetails, SyncProcessCrash, source)
	case result.exitCode == 0 || result.exitCode == 9:
		syncSucceeded = true
		if result.exitCode == 9 {
			slog.Debug("Bisync exit=9 (no files transferred), treating as success", "path", localPath)
		}
		buildSeq, inFlight := w.handleSyncSuccess(localPath, source, result.fromPeer, syncDoneCh, aboutDoneCh, lsjsonDoneCh)
		// Exit 9 transferred nothing, so the previous snapshot still matches
		// disk. Rebuilding would re-walk the whole tree and re-encode every
		// path for an identical file; only a clean sync, pending in-flight
		// paths, or a missing snapshot (first build) needs the walk.
		if result.exitCode == 0 || len(inFlight) > 0 || !fileExists(config.DolphinSnapshotPath(localPath)) {
			w.startSnapshotBuild(localPath, buildSeq, inFlight)
		}
	default:
		slog.Warn("Bisync failed", "path", localPath, "exitCode", result.exitCode)
		w.handleSyncFailure(localPath, result.output, result.exitCode, source)
	}

	if !syncSucceeded {
		w.mu.Lock()
		w.clearInFlightPendingPathsLocked(localPath)
		w.mu.Unlock()
	}
	// Refresh the cached history once per finished sync so GetSyncHistory (tray
	// menu renders) reads the in-memory snapshot instead of
	// reparsing the journal file on disk on every refresh. The result has just
	// been logged by the branches above, so the cache includes it.
	w.withRemoteState(localPath, func(rs *RemoteState) {
		rs.SyncHistory = w.historyProvider.GetHistory(localPath)
	})
	if err := w.exportDolphinRoots(); err != nil {
		slog.Warn("Failed to export dolphin roots", "error", err)
	}

	w.emitStatusUpdate()
	w.processNextCommand(result.rootRemote, syncDoneCh, aboutDoneCh, lsjsonDoneCh)
}

func (w *Watcher) handleSyncSuccess(localPath, source string, fromPeer bool, _ chan syncDone, _ chan aboutDone, _ chan lsjsonDone) (uint64, map[string]uint64) {
	w.historyProvider.LogResult(localPath, SyncSuccess, source, "")
	now := time.Now().UTC()
	w.mutateDiskState(localPath, func(st *RemoteDiskState) {
		st.State = DiskStateIdle
		st.LastSuccess = &now
		st.LastError = nil
		st.ErrorCount = 0
		st.ErrorLog = ""
		st.LockPath = ""
		st.MaxDeleteExceeded = false
		st.IsAuthError = false
		st.IsMarkerError = false
		st.SyncStartTime = nil
		st.PID = 0
	})
	writeSyncTimestamp(localPath, now)

	w.mu.Lock()
	rs := w.state.getRemoteState(localPath)
	// A successful bisync proves the stored credentials work, so give a change
	// listener that stopped on an auth error another chance.
	wasChangeNotifyAuthError := rs.ChangeNotifyAuthError
	rs.ChangeNotifyAuthError = false
	rs.ConsecutiveErrors = 0
	rs.ProviderDegraded = false
	rs.AuthRetryCount = 0
	rs.LastSyncTime = now
	rs.LastOKSyncTime = now
	rs.IsMarkerError = false
	rs.SnapshotBuildSeq++
	buildSeq := rs.SnapshotBuildSeq
	inFlight := clonePendingVersions(rs.InFlightPendingPaths)
	w.acknowledgeRemoteHistoryPathsLocked(localPath, rs.InFlightRemoteHistoryPaths)
	rs.InFlightPendingPaths = nil
	rs.InFlightRemoteHistoryPaths = nil
	onSyncSuccess := w.onSyncSuccess
	w.mu.Unlock()

	if wasChangeNotifyAuthError {
		w.RestartRemoteChangeListeners()
	}
	if remoteCfg := configForPath(w.Cfg, localPath); remoteCfg != nil {
		// handleSyncSuccess is called from the event loop, which is also the
		// only consumer of TriggerCh; a blocking send here could deadlock the
		// watcher for good when the queue is full.
		w.queueTrigger(ForRemote(CmdLsjson, remoteCfg))
		w.sweepStaleLinks(remoteCfg.RemotePath)
		if onSyncSuccess != nil && !fromPeer {
			onSyncSuccess(localPath, remoteCfg.RemotePath)
		}
	}

	return buildSeq, inFlight
}

func (w *Watcher) handleSyncFailure(localPath, output string, exitCode int, source string) {
	result := ClassifySyncResult(exitCode, output)
	w.recordSyncFailure(localPath, output, result, source)
}

func (w *Watcher) recordSyncFailure(localPath, output string, result SyncResult, source string) {
	w.historyProvider.LogResult(localPath, result, source, output)
	errorlog := tailErrorLog(output)

	w.mu.Lock()
	rs := w.state.getRemoteState(localPath)
	rs.ConsecutiveErrors++
	rs.IsMarkerError = false
	errorCount := rs.ConsecutiveErrors
	threshold := w.Cfg.RcloneWatcher.LockErrorThreshold

	if result == SyncAuthError {
		rs.AuthRetryCount++
	}
	authRetryCount := rs.AuthRetryCount
	transientFailure := errorCount < threshold && result != SyncMaxDeleteReached
	w.mu.Unlock()

	w.mutateDiskState(localPath, func(st *RemoteDiskState) {
		st.ErrorCount = errorCount
		st.State = DiskStateIdle
		st.SyncStartTime = nil
		st.PID = 0
		st.IsMarkerError = false

		if result == SyncAuthError {
			st.LastError = nil
			st.ErrorLog = errorlog
			if authRetryCount >= MaxAuthReinvocations {
				st.IsAuthError = true
			}
		} else {
			st.IsAuthError = false
			st.ErrorLog = errorlog
			if errorCount >= threshold {
				now := time.Now().UTC()
				st.LastError = &now
			} else {
				st.LastError = nil
			}
		}

		st.MaxDeleteExceeded = result == SyncMaxDeleteReached

		if matches := lockFileRE.FindStringSubmatch(output); len(matches) > 1 {
			st.LockPath = ansiEscapeRE.ReplaceAllString(matches[1], "")
		}
	})

	if transientFailure {
		w.checkProviderStatus(localPath)
	}
}

func tailErrorLog(output string) string {
	if runes := []rune(output); len(runes) > 4096 {
		return string(runes[len(runes)-4096:])
	}
	return output
}

type rcloneResourceProfile struct {
	transfers  string
	checkers   string
	bufferSize string
}

var managedResourceFlags = map[string]struct{}{
	rcloneFlagBufferSize:         {},
	rcloneFlagCheckers:           {},
	rcloneFlagMultiThreadStreams: {},
	rcloneFlagTransfers:          {},
}

func buildBisyncArgs(configPath string, commonArgs []string, remoteCfg *config.RcloneRemoteConfig, pendingCount int, resync, bypassMaxDelete bool) []string {
	profile := resourceProfileForPendingCount(pendingCount)
	args := []string{
		rcloneFlagConfig, configPath,
		rcloneCmdBisync, remoteCfg.LocalPath, remoteCfg.RemotePath,
		"--retries=3", "--retries-sleep=2s",
		rcloneFlagCreateEmptySrcDirs, rcloneFlagResilient, rcloneFlagRecover,
		rcloneFlagVerbose, rcloneFlagDriveSkipGdocs, rcloneFlagFixCase,
		rcloneFlagModifyWindow, "1s",
		// if delete percent over this, we get a warning and can be overriden
		rcloneFlagMaxDelete, "50", rcloneFlagMaxLock, "30m", // max lock beyond possible LAN-lock gap.
		rcloneFlagBufferSize, profile.bufferSize, rcloneFlagUseMmap,
		rcloneFlagMultiThreadStreams, "0",
		rcloneFlagTransfers, profile.transfers, rcloneFlagCheckers, profile.checkers,
	}
	if resync {
		args = append(args, rcloneFlagResync, rcloneFlagResyncMode, "newer")
	}
	if bypassMaxDelete {
		args = append(args, rcloneFlagForce)
	}

	if remoteCfg.LocalBackupDir != "" {
		args = append(args, rcloneFlagBackupDir1, remoteCfg.LocalBackupDir)
	}
	if remoteCfg.RemoteBackupDir != "" {
		args = append(args, rcloneFlagBackupDir2, remoteCfg.RemoteBackupDir)
	}

	finalCommonArgs := stripManagedResourceArgs(commonArgs)
	finalExtraArgs := stripManagedResourceArgs(remoteCfg.ExtraArgs)

	// --no-traverse is incompatible with bisync listings; always strip it.
	finalCommonArgs = lo.Without(finalCommonArgs, rcloneFlagNoTraverse)
	finalExtraArgs = lo.Without(finalExtraArgs, rcloneFlagNoTraverse)

	if pendingCount > 200 {
		if !slices.Contains(finalCommonArgs, rcloneFlagFastList) && !slices.Contains(finalExtraArgs, rcloneFlagFastList) {
			finalExtraArgs = append(finalExtraArgs, rcloneFlagFastList)
		}
	}

	if remoteCfg.FileHistory.Enabled {
		patterns, err := history.NewStore(remoteCfg.LocalPath, remoteCfg.FileHistory.Directory).ExcludePatterns()
		if err != nil {
			slog.Warn("Could not construct file history exclusions", "path", remoteCfg.LocalPath, "error", err)
			patterns = []string{"/.history/**"}
		}
		// These precede user exclusions. Config validation rejects include and
		// filter rules that could otherwise make history visible to bisync.
		filters := make([]string, 0, len(patterns)*2)
		for _, pattern := range patterns {
			filters = append(filters, rcloneFlagExclude, pattern)
		}
		args = append(args, filters...)
	}

	args = append(args, finalCommonArgs...)
	args = append(args, finalExtraArgs...)
	return args
}

func resourceProfileForPendingCount(pendingCount int) rcloneResourceProfile {
	switch {
	case pendingCount > 250:
		return rcloneResourceProfile{transfers: "4", checkers: "8", bufferSize: "1M"}
	case pendingCount > 2:
		return rcloneResourceProfile{transfers: "2", checkers: "4", bufferSize: "1M"}
	default:
		return rcloneResourceProfile{transfers: "1", checkers: "2", bufferSize: "1M"}
	}
}

func stripManagedResourceArgs(args []string) []string {
	if len(args) == 0 {
		return nil
	}
	out := make([]string, 0, len(args))
	for i := 0; i < len(args); i++ {
		arg := args[i]
		if _, ok := managedResourceFlags[arg]; ok {
			if i+1 < len(args) && !strings.HasPrefix(args[i+1], "-") {
				i++
			}
			continue
		}
		if isManagedFlagAssignment(arg, managedResourceFlags) {
			continue
		}
		out = append(out, arg)
	}
	return out
}

func isManagedFlagAssignment(arg string, flags map[string]struct{}) bool {
	for flag := range flags {
		if strings.HasPrefix(arg, flag+"=") {
			return true
		}
	}
	return false
}
