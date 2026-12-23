// Accessors for cached sync history and watcher state.

package watcher

import (
	"os"
	"path/filepath"
	"strings"
	"time"

	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/config"
	"github.com/samber/lo"
)

func (w *Watcher) GetAllStatuses() map[string]RemoteStatus {
	return lo.MapValues(w.loadSnapshot().remoteStatuses, func(status RemoteStatus, _ string) RemoteStatus {
		return cloneRemoteStatus(status)
	})
}

func (w *Watcher) GetSyncHistory(localPath string) []SyncHistoryEntry {
	if history := w.loadSnapshot().syncHistory[localPath]; history != nil {
		return cloneSyncHistory(history)
	}
	return cloneSyncHistory(w.historyProvider.GetHistory(localPath))
}

// GetSyncHistoryUncached reads sync history from disk directly.
func GetSyncHistoryUncached(localPath string) []SyncHistoryEntry {
	pathID := config.GetPathID(localPath)
	logFile := filepath.Join(config.HistoryDir(), pathID+".log")

	data, err := os.ReadFile(logFile)
	if err != nil {
		return nil
	}

	return lo.FilterMap(latestJournalLines(data, 30), func(line string, _ int) (SyncHistoryEntry, bool) {
		parts := strings.SplitN(line, ",", 4)
		if len(parts) < 2 {
			return SyncHistoryEntry{}, false
		}
		ts, err := time.Parse(time.RFC3339, parts[0])
		if err != nil {
			ts = time.Now().UTC()
		}
		entry := SyncHistoryEntry{Timestamp: ts, Result: ParseSyncResult(parts[1])}
		if len(parts) >= 3 {
			// parts[2] is a subslice of the whole journal line, which in turn
			// shares the backing array of the file read above. Storing it
			// directly pinned the entire log buffer in the live heap for as long
			// as the history entry was retained, so detach the small string.
			entry.Source = strings.Clone(parts[2])
		}
		return entry, true
	})
}

func (w *Watcher) GetResyncCommand(localPath string) string {
	remoteCfg := configForPath(w.Cfg, localPath)
	if remoteCfg == nil {
		return ""
	}
	configPath := w.rcloneConfigPath(localPath)

	args := []string{
		w.rcloneExecutable,
		rcloneFlagConfig, configPath,
		rcloneCmdBisync,
		remoteCfg.LocalPath, remoteCfg.RemotePath,
		rcloneFlagCreateEmptySrcDirs,
		rcloneFlagCompare, "size,modtime",
		rcloneFlagResilient, rcloneFlagVerbose,
		rcloneFlagDriveSkipGdocs, rcloneFlagFixCase,
		rcloneFlagResync, rcloneFlagModifyWindow, "1s",
		rcloneFlagMaxDelete, "50",
		rcloneFlagResyncMode, "newer",
	}
	args = append(args, w.Cfg.RcloneWatcher.CommonArgs...)
	args = append(args, remoteCfg.ExtraArgs...)
	if remoteCfg.LocalBackupDir != "" {
		args = append(args, rcloneFlagBackupDir1, remoteCfg.LocalBackupDir)
	}
	if remoteCfg.RemoteBackupDir != "" {
		args = append(args, rcloneFlagBackupDir2, remoteCfg.RemoteBackupDir)
	}
	return shellJoin(args)
}
