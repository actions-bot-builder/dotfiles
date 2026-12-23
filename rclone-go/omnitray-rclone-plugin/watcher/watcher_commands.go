// Queues and merges watcher commands sent to the tray.

package watcher

import (
	"log/slog"
	"slices"
	"time"

	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/config"
)

func (w *Watcher) enqueueCommand(cmd QueuedCommand, syncDoneCh chan syncDone, aboutDoneCh chan aboutDone, lsjsonDoneCh chan lsjsonDone) {
	remoteCfg := configForPath(w.Cfg, cmd.LocalPath)
	if remoteCfg == nil || !IsRemoteEnabled(remoteCfg) {
		return
	}
	cmd.RemotePath = remoteCfg.RemotePath
	if !w.queueCommand(cmd, remoteCfg) {
		return
	}

	w.dispatch(cmd, remoteCfg, syncDoneCh, aboutDoneCh, lsjsonDoneCh)
}

// queueCommand enqueues cmd and reports whether it should be dispatched now.
// The lock is released before dispatch to avoid deadlocking startSync.
func (w *Watcher) queueCommand(cmd QueuedCommand, remoteCfg *config.RcloneRemoteConfig) bool {
	rootRemote := config.GetRootRemote(cmd.RemotePath)

	w.mu.Lock()
	defer w.mu.Unlock()

	// Merge with existing queued command to preserve intent (resync, bypass, etc.).
	if queue, ok := w.state.commandQueues[rootRemote]; ok {
		for index, existing := range queue {
			if existing.CmdType == cmd.CmdType && existing.LocalPath == cmd.LocalPath {
				queue[index] = mergeQueuedCommand(existing, cmd)
				return false
			}
		}
	}

	// Queue behind an active command running for this root remote.
	if _, isBusy := w.state.activeCommands[rootRemote]; isBusy {
		w.state.commandQueues[rootRemote] = append(w.state.commandQueues[rootRemote], cmd)
		return false
	}

	if w.deferRateLimitedBisyncLocked(cmd, remoteCfg) {
		return false
	}

	w.state.activeCommands[rootRemote] = cmd.CmdType
	rs := w.state.getRemoteState(cmd.LocalPath)
	rs.hasPendingDelayedBisync = false
	rs.delayedBisyncCmd = nil
	return true
}

// deferRateLimitedBisyncLocked reschedules a non-forced bisync that would run
// sooner than the remote's minimum sync delay. The caller must hold w.mu and
// release it when this reports true.
func (w *Watcher) deferRateLimitedBisyncLocked(cmd QueuedCommand, remoteCfg *config.RcloneRemoteConfig) bool {
	if cmd.CmdType != CmdBisync || cmd.Force {
		return false
	}
	rs := w.state.getRemoteState(cmd.LocalPath)
	if rs.LastAttemptTime.IsZero() {
		return false
	}
	minDelay := w.Cfg.RcloneWatcher.MinSyncDelay
	if remoteCfg.Overrides.MinSyncDelay != nil {
		minDelay = *remoteCfg.Overrides.MinSyncDelay
	}
	remaining := minDelay - time.Since(rs.LastAttemptTime)
	if remaining <= 0 {
		return false
	}
	if rs.hasPendingDelayedBisync {
		if rs.delayedBisyncCmd != nil {
			merged := mergeQueuedCommand(*rs.delayedBisyncCmd, cmd)
			rs.delayedBisyncCmd = &merged
		} else {
			cmdCopy := cmd
			rs.delayedBisyncCmd = &cmdCopy
		}
		return true
	}
	rs.hasPendingDelayedBisync = true
	cmdCopy := cmd
	rs.delayedBisyncCmd = &cmdCopy
	slog.Debug("Rate limiting: delaying bisync command", "remote", cmd.LocalPath, "delay", remaining)
	time.AfterFunc(remaining, func() {
		if !w.IsRunning() {
			return
		}
		var toSend QueuedCommand
		w.mu.Lock()
		rs := w.state.getRemoteState(cmd.LocalPath)
		rs.hasPendingDelayedBisync = false
		if rs.delayedBisyncCmd != nil {
			toSend = *rs.delayedBisyncCmd
			rs.delayedBisyncCmd = nil
		} else {
			toSend = cmd
		}
		w.mu.Unlock()
		if !w.queueTrigger(toSend) {
			slog.Warn("Trigger channel full when retrying delayed command", "remote", cmd.LocalPath)
		}
	})
	return true
}

func (w *Watcher) dispatch(cmd QueuedCommand, remoteCfg *config.RcloneRemoteConfig, syncDoneCh chan syncDone, aboutDoneCh chan aboutDone, lsjsonDoneCh chan lsjsonDone) {
	switch cmd.CmdType {
	case CmdBisync:
		w.startSyncWithOptions(cmd.LocalPath, cmd.Force, cmd.Resync, cmd.BypassMaxDelete, cmd.FromWatcher, cmd.FromPeer, cmd.FromRemoteNotify, syncDoneCh)
	case CmdAbout:
		w.fetchAboutInfo(remoteCfg, aboutDoneCh)
	case CmdLsjson:
		w.fetchLsjsonInfo(remoteCfg, lsjsonDoneCh)
	}
}

// mergeQueuedCommand combines existing and requested queued command flags.
func mergeQueuedCommand(existing, requested QueuedCommand) QueuedCommand {
	merged := existing
	merged.Force = existing.Force || requested.Force
	merged.Resync = existing.Resync || requested.Resync
	merged.BypassMaxDelete = existing.BypassMaxDelete || requested.BypassMaxDelete
	merged.FromWatcher = existing.FromWatcher || requested.FromWatcher
	merged.FromPeer = existing.FromPeer || requested.FromPeer
	merged.FromRemoteNotify = existing.FromRemoteNotify || requested.FromRemoteNotify
	if merged.RemotePath == "" {
		merged.RemotePath = requested.RemotePath
	}
	return merged
}

func (w *Watcher) processNextCommand(rootRemote string, syncDoneCh chan syncDone, aboutDoneCh chan aboutDone, lsjsonDoneCh chan lsjsonDone) {
	w.mu.Lock()
	delete(w.state.activeCommands, rootRemote)

	queue := w.state.commandQueues[rootRemote]
	if len(queue) == 0 {
		w.mu.Unlock()
		return
	}

	cmdIdx := slices.IndexFunc(queue, func(c QueuedCommand) bool { return c.CmdType == CmdBisync })
	if cmdIdx < 0 {
		cmdIdx = 0
	}

	cmd := queue[cmdIdx]
	queue = slices.Delete(queue, cmdIdx, cmdIdx+1)
	if len(queue) == 0 {
		delete(w.state.commandQueues, rootRemote)
	} else {
		w.state.commandQueues[rootRemote] = queue
	}

	remoteCfg := configForPath(w.Cfg, cmd.LocalPath)
	if remoteCfg == nil {
		slog.Warn("processNextCommand: remote config not found for path", "path", cmd.LocalPath)
		w.mu.Unlock()
		w.processNextCommand(rootRemote, syncDoneCh, aboutDoneCh, lsjsonDoneCh)
		return
	}

	// Perform rate limit check while STILL holding the write lock
	if w.deferRateLimitedBisyncLocked(cmd, remoteCfg) {
		w.mu.Unlock()
		w.processNextCommand(rootRemote, syncDoneCh, aboutDoneCh, lsjsonDoneCh)
		return
	}

	w.state.activeCommands[rootRemote] = cmd.CmdType
	rs := w.state.getRemoteState(cmd.LocalPath)
	rs.hasPendingDelayedBisync = false
	rs.delayedBisyncCmd = nil
	w.mu.Unlock()

	w.dispatch(cmd, remoteCfg, syncDoneCh, aboutDoneCh, lsjsonDoneCh)
}
