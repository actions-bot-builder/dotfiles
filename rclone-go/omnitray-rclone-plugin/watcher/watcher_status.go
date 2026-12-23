// Resolves enabled remotes and reports watcher status.

package watcher

import (
	"fmt"
	"slices"
	"time"

	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/config"
)

// enabledRemotes returns the remotes this host runs, in config order.
func enabledRemotes(remotes []config.RcloneRemoteConfig) []*config.RcloneRemoteConfig {
	enabled := make([]*config.RcloneRemoteConfig, 0, len(remotes))
	for i := range remotes {
		if IsRemoteEnabled(&remotes[i]) {
			enabled = append(enabled, &remotes[i])
		}
	}
	return enabled
}

func (w *Watcher) SetNotificationCallback(cb NotificationCallback) {
	w.onNotificationMu.Lock()
	defer w.onNotificationMu.Unlock()
	if dn, ok := w.notifier.(*defaultNotifier); ok {
		dn.cb = cb
	}
}

func (w *Watcher) performConfigBackupCheck() {
	for _, remote := range enabledRemotes(w.Cfg.RcloneWatcher.Remotes) {
		configPath := w.rcloneConfigPath(remote.LocalPath)
		if !fileExists(configPath) {
			continue
		}
		remoteName := config.GetRootRemote(remote.RemotePath)
		if validateRcloneConfig(configPath, &remoteName) {
			backupKnownGoodConfig(configPath)
		}
	}
}

func (w *Watcher) recalculateAllStatuses() {
	statuses := make(map[string]RemoteStatus)
	for _, remote := range enabledRemotes(w.Cfg.RcloneWatcher.Remotes) {
		rs := w.state.getRemoteState(remote.LocalPath)
		diskState := w.ReadDiskState(config.GetPathID(remote.LocalPath))
		statuses[remote.LocalPath] = getRemoteStatus(w.Cfg, remote, rs, diskState)
	}
	w.state.remoteStatuses = statuses
}

func (w *Watcher) emitStatusUpdate() {
	w.mu.Lock()
	w.recalculateAllStatuses()
	w.publishSnapshotLocked()
	w.mu.Unlock()

	omnitray.Signal(w.statusUpdateCh)
}

// IsRemoteEnabled reports whether the remote is configured for this host.
func IsRemoteEnabled(remote *config.RcloneRemoteConfig) bool {
	return config.EnabledOnHost(remote, getHostname())
}

func ConfigForPath(cfg *config.AppConfig, localPath string) *config.RcloneRemoteConfig {
	return configForPath(cfg, localPath)
}

func configForPath(cfg *config.AppConfig, localPath string) *config.RcloneRemoteConfig {
	index := slices.IndexFunc(cfg.RcloneWatcher.Remotes, func(r config.RcloneRemoteConfig) bool {
		return r.LocalPath == localPath
	})
	if index < 0 {
		return nil
	}
	return &cfg.RcloneWatcher.Remotes[index]
}

const (
	statusSuffixAuthError         = "AUTH ERROR ⚠️ (Reconnect needed)"
	statusSuffixPaused            = "Paused"
	statusSuffixDeleteLimit       = "DELETE LIMIT REACHED"
	statusSuffixMarkerError       = "MARKER ERROR 🔑"
	statusSuffixFailed            = "FAILED ❌"
	statusSuffixReconnectListener = "RECONNECT CHANGE LISTENER 🔑"
	statusSuffixOK                = "OK"
	statusSuffixIdle              = "Idle"
	statusSuffixDegraded          = "(degraded)"

	// The one status icon not offered by the config: a transient warning is not
	// worth a per-remote override.
	statusIconWarning = "emblem-important-symbolic"
)

func getRemoteStatus(cfg *config.AppConfig, remote *config.RcloneRemoteConfig, rs *RemoteState, diskState RemoteDiskState) RemoteStatus {
	status := RemoteStatus{
		PathName:          config.GetDisplayName(remote.LocalPath),
		FreeSpace:         -1,
		TotalSpace:        -1,
		UsedSpace:         -1,
		Duplicates:        rs.DuplicateFiles,
		HasHashWarning:    rs.HasHashWarning,
		IsMarkerError:     rs.IsMarkerError,
		ConsecutiveErrors: rs.ConsecutiveErrors,
	}

	if rs.AboutInfo != nil {
		status.FreeSpace = rs.AboutInfo.Free
		status.TotalSpace = rs.AboutInfo.Total
		status.UsedSpace = rs.AboutInfo.Used
	}

	alertFreeMB := cfg.RcloneWatcher.StorageAlertFreeMB
	if remote.Overrides.StorageAlertFreeMB != nil {
		alertFreeMB = *remote.Overrides.StorageAlertFreeMB
	}
	if alertFreeMB > 0 && status.FreeSpace >= 0 {
		alertFreeBytes := int64(alertFreeMB) * 1024 * 1024
		if status.FreeSpace < alertFreeBytes {
			status.IsStorageAlert = true
		}
	}

	if rs.AuthRetryCount >= MaxAuthReinvocations {
		status.DisplayText = fmt.Sprintf("%s: %s", status.PathName, statusSuffixAuthError)
		status.IconName = cfg.Icons.ReconnectMenu
		status.IsCriticalError = true
		return status
	}

	if rs.IsPaused {
		status.DisplayText = fmt.Sprintf("%s: %s", status.PathName, statusSuffixPaused)
		status.IconName = cfg.Icons.PausedMenu
		status.IsPaused = true
		return status
	}

	if !rs.SyncStartTime.IsZero() {
		status.DisplayText = fmt.Sprintf("%s: Syncing (%s)", status.PathName, omnitray.FormatRelativeTime(rs.SyncStartTime))
		status.IconName = cfg.Icons.SyncingMenu
		status.IsSyncing = true
		return status
	}

	if diskState.MaxDeleteExceeded {
		status.DisplayText = fmt.Sprintf("%s: %s", status.PathName, statusSuffixDeleteLimit)
		status.IconName = cfg.Icons.ErrorMenu
		status.IsCriticalError = true
		status.MaxDeleteReached = true
		if !rs.LastAttemptTime.IsZero() {
			status.LastSync = &rs.LastAttemptTime
		}
		return status
	}

	if rs.IsMarkerError {
		status.DisplayText = fmt.Sprintf("%s: %s", status.PathName, statusSuffixMarkerError)
		status.IconName = cfg.Icons.ErrorMenu
		status.IsCriticalError = true
		return status
	}

	threshold := cfg.RcloneWatcher.LockErrorThreshold
	if rs.ConsecutiveErrors > 0 {
		if !rs.LastAttemptTime.IsZero() {
			status.LastSync = &rs.LastAttemptTime
		}
		if rs.ConsecutiveErrors >= threshold {
			status.DisplayText = fmt.Sprintf("%s: %s", status.PathName, statusSuffixFailed)
			status.IconName = cfg.Icons.ErrorMenu
			status.IsCriticalError = true
		} else {
			status.DisplayText = fmt.Sprintf("%s: Failing (%d/%d) ⚠️", status.PathName, rs.ConsecutiveErrors, threshold)
			if rs.ProviderDegraded {
				status.DisplayText += " " + statusSuffixDegraded
			}
			status.IconName = statusIconWarning
			if rs.ConsecutiveErrors >= 2 {
				status.IsWarning = true
			}
		}
		if diskState.LockPath != "" {
			status.HasLockError = true
		}
		return status
	}

	if diskState.LastError != nil || diskState.IsAuthError {
		status.DisplayText = fmt.Sprintf("%s: %s", status.PathName, statusSuffixFailed)
		status.IconName = cfg.Icons.ErrorMenu
		status.IsCriticalError = true
		if !rs.LastAttemptTime.IsZero() {
			status.LastSync = &rs.LastAttemptTime
		}
		if diskState.LockPath != "" {
			status.HasLockError = true
		}
		return status
	}

	// The sync itself works, but cloud changes are no longer picked up until
	// the user reconnects this remote's change listener.
	if rs.ChangeNotifyAuthError {
		status.DisplayText = fmt.Sprintf("%s: %s", status.PathName, statusSuffixReconnectListener)
		status.IconName = cfg.Icons.ReconnectMenu
		status.IsWarning = true
		if !rs.LastOKSyncTime.IsZero() {
			status.LastSync = &rs.LastOKSyncTime
		}
		return status
	}

	if !rs.LastOKSyncTime.IsZero() {
		effectiveInterval := remote.PeriodicInterval(cfg.RcloneWatcher.PeriodicSyncInterval)
		if time.Since(rs.LastOKSyncTime) > effectiveInterval*2 {
			status.IsOverdue = true
		}
	}

	if !rs.LastOKSyncTime.IsZero() {
		status.LastSync = &rs.LastOKSyncTime
		status.DisplayText = fmt.Sprintf("%s: %s", status.PathName, statusSuffixOK)
		status.IconName = cfg.Icons.SuccessMenu
		return status
	}

	status.DisplayText = fmt.Sprintf("%s: %s", status.PathName, statusSuffixIdle)
	status.IconName = cfg.Icons.IdleMenu
	return status
}
