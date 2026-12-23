// Runtime state, controls and cached about data for the watcher.

package watcher

import (
	"context"
	"log/slog"
	"os"
	"time"

	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/config"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/types"
	"github.com/samber/lo"
)

type aboutCacheEntry struct {
	Free        int64 `json:"free"`
	Total       int64 `json:"total"`
	Used        int64 `json:"used"`
	WarningSent bool  `json:"warning_sent"`
}

type watcherSnapshot struct {
	running         bool
	activeBisyncs   int
	remoteStatuses  map[string]RemoteStatus
	latestFiles     map[string][]types.FileChange
	latestFilesAt   map[string]time.Time
	duplicates      map[string][]string
	syncHistory     map[string][]SyncHistoryEntry
	markerOverrides map[string]string
}

type watcherControlKind int

const (
	watcherControlPause watcherControlKind = iota
	watcherControlSetMarker
	watcherControlForceStop
	watcherControlFixLock
)

type watcherControl struct {
	kind       watcherControlKind
	localPath  string
	paused     bool
	markerName string
	done       chan struct{}
}

type watcherCronEvent int

const (
	watcherCronSelfHeal watcherCronEvent = iota
	watcherCronAbout
	watcherCronLsjson
)

// The periodic sweeps are multiples of one tick, so a single ticker drives all
// of them instead of one goroutine and wake-up stream each.
const (
	cronTick        = time.Minute
	cronLsjsonTicks = 5  // rclone lsjson refresh, every 5 minutes
	cronAboutTicks  = 60 // rclone about refresh, every hour
)

func cloneTimePtr(value *time.Time) *time.Time {
	if value == nil {
		return nil
	}
	clone := *value
	return &clone
}

func cloneStrings(values []string) []string {
	if len(values) == 0 {
		return nil
	}
	return append([]string(nil), values...)
}

func cloneSyncHistory(values []SyncHistoryEntry) []SyncHistoryEntry {
	if len(values) == 0 {
		return nil
	}
	return append([]SyncHistoryEntry(nil), values...)
}

func cloneFileChanges(values []types.FileChange) []types.FileChange {
	if len(values) == 0 {
		return nil
	}
	return lo.Map(values, func(value types.FileChange, _ int) types.FileChange {
		return types.FileChange{
			Path:         value.Path,
			Status:       value.Status,
			ModifiedTime: cloneTimePtr(value.ModifiedTime),
		}
	})
}

func cloneRemoteStatus(status RemoteStatus) RemoteStatus {
	status.LastSync = cloneTimePtr(status.LastSync)
	status.Duplicates = cloneStrings(status.Duplicates)
	return status
}

func (w *Watcher) loadSnapshot() *watcherSnapshot {
	if snapshot := w.snapshot.Load(); snapshot != nil {
		return snapshot
	}
	w.mu.RLock()
	defer w.mu.RUnlock()
	return w.publishSnapshotLocked()
}

func (w *Watcher) publishSnapshotLocked() *watcherSnapshot {
	snapshot := &watcherSnapshot{
		running:         w.state.running,
		activeBisyncs:   len(w.state.syncCancels),
		latestFiles:     make(map[string][]types.FileChange, len(w.state.remotes)),
		latestFilesAt:   make(map[string]time.Time, len(w.state.remotes)),
		duplicates:      make(map[string][]string, len(w.state.remotes)),
		syncHistory:     make(map[string][]SyncHistoryEntry, len(w.state.remotes)),
		markerOverrides: make(map[string]string, len(w.state.remotes)),
	}

	snapshot.remoteStatuses = lo.MapValues(w.state.remoteStatuses, func(status RemoteStatus, _ string) RemoteStatus {
		return cloneRemoteStatus(status)
	})
	for localPath, remoteState := range w.state.remotes {
		if remoteState == nil {
			continue
		}
		if len(remoteState.LatestFiles) > 0 {
			snapshot.latestFiles[localPath] = cloneFileChanges(remoteState.LatestFiles)
		}
		if !remoteState.LatestFilesFetchedAt.IsZero() {
			snapshot.latestFilesAt[localPath] = remoteState.LatestFilesFetchedAt
		}
		if len(remoteState.DuplicateFiles) > 0 {
			snapshot.duplicates[localPath] = cloneStrings(remoteState.DuplicateFiles)
		}
		if len(remoteState.SyncHistory) > 0 {
			snapshot.syncHistory[localPath] = cloneSyncHistory(remoteState.SyncHistory)
		}
		if remoteState.RuntimeMarkerOverrides != "" {
			snapshot.markerOverrides[localPath] = remoteState.RuntimeMarkerOverrides
		}
	}

	w.snapshot.Store(snapshot)
	return snapshot
}

var controlApplyTimeout = 5 * time.Second

func (w *Watcher) sendControl(control watcherControl) bool {
	snapshot := w.loadSnapshot()
	if snapshot == nil || !snapshot.running {
		return false
	}
	control.done = make(chan struct{})
	if !omnitray.TrySend(w.controlCh, control) {
		slog.Warn("Control channel full; applying change without the event loop")
		return false
	}
	select {
	case <-control.done:
		return true
	case <-time.After(controlApplyTimeout):
		slog.Warn("Timed out waiting for the watcher event loop to apply a control message")
		return false
	}
}

// queueTrigger enqueues a command without blocking to avoid deadlocking the event loop.
func (w *Watcher) queueTrigger(cmd QueuedCommand) bool {
	if !omnitray.TrySend(w.TriggerCh, cmd) {
		slog.Warn("Trigger channel full; command dropped", "cmd", cmd.CmdType, "remote", cmd.LocalPath)
		return false
	}
	return true
}

// QueueCommand enqueues a command for the watcher without blocking.
func (w *Watcher) QueueCommand(cmd QueuedCommand) bool {
	return w.queueTrigger(cmd)
}

func (w *Watcher) handleControl(control watcherControl) {
	defer close(control.done)

	switch control.kind {
	case watcherControlPause:
		w.applyPause(control.localPath, control.paused)
	case watcherControlSetMarker:
		w.applySetMarker(control.localPath, control.markerName)
	case watcherControlForceStop:
		w.applyForceStop(control.localPath)
	case watcherControlFixLock:
		w.applyFixLock(control.localPath)
	}
}

func (w *Watcher) applyPause(localPath string, paused bool) {
	w.mutateDiskState(localPath, func(st *RemoteDiskState) { st.IsDisabled = paused })
	w.withRemoteState(localPath, func(rs *RemoteState) { rs.IsPaused = paused })
	if err := w.exportDolphinRoots(); err != nil {
		slog.Warn("Failed to export dolphin roots", "error", err)
	}
	w.emitStatusUpdate()
}

func (w *Watcher) applySetMarker(localPath, markerName string) {
	w.withRemoteState(localPath, func(rs *RemoteState) { rs.RuntimeMarkerOverrides = markerName })
	w.mu.Lock()
	w.publishSnapshotLocked()
	w.mu.Unlock()
}

func (w *Watcher) applyForceStop(localPath string) {
	w.mu.Lock()
	if cancel, ok := w.state.syncCancels[localPath]; ok {
		cancel()
		delete(w.state.syncCancels, localPath)
	}
	w.publishSnapshotLocked()
	w.mu.Unlock()

	w.mutateDiskState(localPath, func(st *RemoteDiskState) {
		st.State = DiskStateIdle
		st.PID = 0
		st.SyncStartTime = nil
		st.IsAuthError = false
		st.LockPath = ""
	})
	w.emitStatusUpdate()
}

func (w *Watcher) applyFixLock(localPath string) {
	w.mu.RLock()
	_, active := w.state.syncCancels[localPath]
	w.mu.RUnlock()
	if active || hasLiveBisync(w.Cfg.StatusDir, localPath) {
		slog.Warn("Refusing to fix lock: bisync process is currently running", "path", localPath)
		return
	}

	pathID := config.GetPathID(localPath)
	lockPath := w.ReadDiskState(pathID).LockPath
	if lockPath == "" {
		return
	}
	if err := os.Remove(lockPath); err != nil && !os.IsNotExist(err) {
		slog.Warn("Failed to remove rclone lock file", "path", lockPath, "error", err)
	}

	w.mutateDiskState(localPath, func(st *RemoteDiskState) {
		st.LastError = nil
		st.LockPath = ""
	})
	if snapshot := w.loadSnapshot(); snapshot != nil && snapshot.running {
		w.queueTrigger(QueuedCommand{
			CmdType:   CmdBisync,
			LocalPath: localPath,
			Force:     true,
			Resync:    false,
		})
	}
}

func emitCronEvent(ch chan<- watcherCronEvent, event watcherCronEvent) {
	omnitray.TrySend(ch, event)
}

func (w *Watcher) startCronEmitter(ctx context.Context, cronCh chan<- watcherCronEvent) {
	remotes := enabledRemotes(w.Cfg.RcloneWatcher.Remotes)
	if len(remotes) == 0 {
		// Every sweep below iterates the enabled remotes. With none on this host
		// all three would wake once a minute to do nothing, so an idle watcher
		// stays asleep instead.
		slog.Debug("Watcher: no enabled remotes; periodic sweeps stay off")
		return
	}
	for _, remote := range remotes {
		go w.runPeriodicSync(ctx, remote)
		if remote.FileHistory.Enabled {
			go w.maintainHistory(ctx, remote)
		}
	}

	ticks := 0
	go omnitray.Every(ctx, cronTick, func() {
		ticks++
		emitCronEvent(cronCh, watcherCronSelfHeal)
		if ticks%cronLsjsonTicks == 0 {
			emitCronEvent(cronCh, watcherCronLsjson)
		}
		if ticks%cronAboutTicks == 0 {
			emitCronEvent(cronCh, watcherCronAbout)
		}
	})
}
