// Builds the rclone plugin tray menu and remote submenus.

package rclone

import (
	"fmt"
	"path/filepath"

	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray"
	pluginapi "github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-plugin-api"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/config"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/watcher"
	"github.com/samber/lo"
)

func (p *RclonePlugin) buildRemoteMenu(remote *config.RcloneRemoteConfig, statuses map[string]watcher.RemoteStatus) pluginapi.MenuItem {
	localPath := remote.LocalPath
	displayName := config.GetDisplayName(localPath)
	rootRemote := config.GetRootRemote(remote.RemotePath)
	configPath := config.GetRcloneConfigPath(localPath)

	if !watcher.FileExists(configPath) {
		return pluginapi.NewSubMenu(
			fmt.Sprintf("%s%s (not configured)", iconIdle, displayName),
			[]pluginapi.MenuItem{
				pluginapi.NewAction(
					fmt.Sprintf("🔑  Connect account (rclone config for '%s')", rootRemote),
					true,
					pluginapi.PluginAction(ActionConnectAccount, localPath),
				),
			},
		)
	}

	status, hasStatus := statuses[localPath]
	hasDuplicates := hasStatus && len(status.Duplicates) > 0
	hasHashWarning := hasStatus && status.HasHashWarning

	title := p.buildRemoteTitle(displayName, status, hasStatus)
	icon := p.buildRemoteIcon(status, hasStatus, hasDuplicates, hasHashWarning)

	var sub []pluginapi.MenuItem

	if hasStatus && status.IsPaused {
		sub = append(sub, pluginapi.NewAction("▶  Resume syncing", true, pluginapi.PluginAction(ActionResume, localPath)))
	} else {
		sub = append(sub, pluginapi.NewAction("⏸  Pause syncing", true, pluginapi.PluginAction(ActionPause, localPath)))
	}
	sub = append(sub, pluginapi.NewAction("📋  Open log file", true, pluginapi.PluginAction(ActionOpenLog, localPath)))
	sub = append(sub, pluginapi.NewAction("🖥  Follow live log", true, pluginapi.PluginAction(ActionFollowLog, localPath)))
	sub = append(sub, pluginapi.Separator())
	sub = append(sub, pluginapi.NewAction("↺  Trigger sync", true, pluginapi.PluginAction(ActionTrigger, localPath)))
	sub = append(sub, pluginapi.NewAction("⏹  Force stop sync", true, pluginapi.PluginAction(ActionForceStop, localPath)))
	sub = append(sub, pluginapi.Separator())
	sub = append(sub, pluginapi.NewAction("🔌  Copy reconnect command", true, pluginapi.PluginAction(ActionReconnect, localPath)))

	if hasStatus && status.HasLockError {
		lockLabel := "🔒  Fix lock file"
		if status.NeedsResync {
			lockLabel = "⚠  Resync needed"
		}
		sub = append(sub, pluginapi.NewAction(lockLabel, true, pluginapi.PluginAction(ActionFixLock, localPath)))
	}
	if hasStatus && status.IsMarkerError {
		sub = append(sub, pluginapi.NewAction("🔑  Generate marker file", true, pluginapi.PluginAction(ActionGenerateMarker, localPath)))
	}

	if hasStatus && status.MaxDeleteReached {
		sub = append(sub, pluginapi.NewLabel("Deletion safety limit reached. Review the log and both sides before approving."))
		sub = append(sub, pluginapi.NewAction("⚠  Approve deletions once (--force)", true, pluginapi.PluginAction(ActionApproveDeletes, localPath)))
	} else {
		sub = append(sub, pluginapi.NewAction("↻  Run Resync", true, pluginapi.PluginAction(ActionResync, localPath)))
	}
	sub = append(sub, pluginapi.NewAction("🔍  Fetch remote info", true, pluginapi.PluginAction(ActionFetchInfo, localPath)))
	sub = append(sub, pluginapi.NewAction("🖥  View in Terminal (lsjson)", true, pluginapi.PluginAction(ActionViewLSJSON, localPath)))
	sub = append(sub, p.buildHistorySubMenu(localPath))

	if hasDuplicates {
		sub = append(sub, p.buildConflictsSubMenu(localPath, status.Duplicates))
	}
	if hasHashWarning {
		sub = append(sub, pluginapi.NewLabel("⚠  Hash blank warnings detected — add --ignore-checksum to extra args"))
	}

	sub = append(sub, p.buildOpenLocationSubMenu(remote))

	return pluginapi.NewSubMenu(icon+title, sub).WithKey("remote_root:" + localPath)
}

func (p *RclonePlugin) buildRemoteTitle(displayName string, status watcher.RemoteStatus, hasStatus bool) string {
	title := displayName
	if hasStatus && status.DisplayText != "" {
		title = status.DisplayText
	}
	if hasStatus && status.LastSync != nil && !status.IsSyncing && !status.IsCriticalError && !status.IsPaused {
		title += " " + omnitray.FormatRelativeTime(*status.LastSync)
	}
	if hasStatus && status.TotalSpace > 0 {
		usedGB := float64(status.UsedSpace) / (1024 * 1024 * 1024)
		totalGB := float64(status.TotalSpace) / (1024 * 1024 * 1024)
		title += fmt.Sprintf(" [%.1f/%.1fG]", usedGB, totalGB)
	}
	return title
}

func (p *RclonePlugin) buildRemoteIcon(status watcher.RemoteStatus, hasStatus, hasDuplicates, hasHashWarning bool) string {
	if !hasStatus {
		return iconIdle
	}
	switch {
	case status.IsCriticalError:
		return iconError
	case status.IsSyncing:
		return iconSyncing
	case status.IsPaused:
		return iconPaused
	case hasDuplicates || hasHashWarning || status.IsWarning:
		return iconWarning
	case status.LastSync != nil:
		return iconOK
	default:
		return iconIdle
	}
}

func (p *RclonePlugin) buildHistorySubMenu(localPath string) pluginapi.MenuItem {
	history := lo.Take(p.watcher.GetSyncHistory(localPath), maxMenuEntries)
	items := lo.Map(history, func(entry watcher.SyncHistoryEntry, _ int) pluginapi.MenuItem {
		source := ""
		if entry.Source != "" {
			source = fmt.Sprintf(" (%s)", entry.Source)
		}
		return pluginapi.NewLabel(fmt.Sprintf("[%s] %s%s",
			entry.Timestamp.Local().Format("02-01 15:04:05"), entry.Result.String(), source))
	})
	if len(items) == 0 {
		items = []pluginapi.MenuItem{pluginapi.NewLabel("No history available")}
	}
	return pluginapi.NewSubMenu("📜  Execution History", items).WithKey("history:" + localPath)
}

func (p *RclonePlugin) buildConflictsSubMenu(localPath string, duplicates []string) pluginapi.MenuItem {
	items := lo.Map(duplicates, func(duplicate string, _ int) pluginapi.MenuItem {
		return pluginapi.NewAction(
			fmt.Sprintf("⚠  %s", duplicate),
			true,
			pluginapi.OpenInFileManager(filepath.Join(localPath, duplicate)),
		)
	})
	return pluginapi.NewSubMenu(
		fmt.Sprintf("⚠  Conflicts (%d)", len(duplicates)),
		items,
	).WithKey("conflicts:" + localPath)
}

func (p *RclonePlugin) buildOpenLocationSubMenu(remote *config.RcloneRemoteConfig) pluginapi.MenuItem {
	items := []pluginapi.MenuItem{
		pluginapi.NewAction("📂  Local folder", true, pluginapi.OpenPath(remote.LocalPath)),
	}
	if remote.URL != "" {
		items = append(items, pluginapi.NewAction("🌐  Remote (browser)", true, pluginapi.OpenURL(remote.URL)))
	}
	return pluginapi.NewSubMenu("📂  Open location", items).WithKey("open_location:" + remote.LocalPath)
}
