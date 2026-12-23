// OmniTray rclone plugin lifecycle and command handling.

package rclone

import (
	"context"
	"fmt"
	"log/slog"
	"os"
	"path/filepath"
	"slices"
	"strings"
	"sync/atomic"
	"time"

	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray"
	pluginapi "github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-plugin-api"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/config"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/links"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/types"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/watcher"
	"github.com/samber/lo"
)

const (
	maxMenuEntries        = 30
	connectAccountPoll    = 3 * time.Second
	connectAccountTimeout = 10 * time.Minute
	syncWarningBootGrace  = 5 * time.Minute

	iconIdle    = "○  "
	iconOK      = "●  "
	iconSyncing = "↺  "
	iconPaused  = "⏸  "
	iconError   = "✗  "
	iconWarning = "⚠  "

	widgetKeyBlocked      = "blocked"
	widgetKeyRemoteErrors = "remote_errors"
	widgetKeyRemotes      = "remotes"
	widgetKeyLinks        = "links"
)

type TerminalRunner interface {
	Run(bashCmd string) error
}

type TerminalRunnerFunc func(string) error

func (f TerminalRunnerFunc) Run(cmd string) error { return f(cmd) }

type RclonePlugin struct {
	pluginapi.BasePlugin
	cfg       *config.AppConfig
	watcher   *watcher.Watcher
	triggerCh chan watcher.QueuedCommand
	statusRx  chan struct{}
	// terminal is called for all terminal launches. Defaults to
	// omnitray.RunTerminal; tests replace it with a no-op.
	terminal     TerminalRunner
	clipboard    func(context.Context, string) error
	runCtx       atomic.Pointer[context.Context]
	startTime    time.Time
	systemUptime func() (time.Duration, error)
}

func NewRclonePlugin(cfg *config.AppConfig) *RclonePlugin {
	statusUpdateCh := make(chan struct{}, 16)
	w, triggerCh := watcher.New(cfg, statusUpdateCh)

	return &RclonePlugin{
		cfg:          cfg,
		watcher:      w,
		triggerCh:    triggerCh,
		statusRx:     statusUpdateCh,
		terminal:     TerminalRunnerFunc(omnitray.RunTerminal),
		clipboard:    omnitray.CopyToClipboard,
		startTime:    time.Now(),
		systemUptime: readSystemUptime,
	}
}

func (p *RclonePlugin) ID() string { return "rclone" }

func (p *RclonePlugin) MenuItems() []pluginapi.MenuItem {
	if !p.cfg.RcloneWatcher.Enabled {
		return nil
	}

	statuses := p.watcher.GetAllStatuses()

	stateIcon := "○"
	stateText := "Stopped"
	if p.watcher.IsRunning() {
		stateIcon = "●"
		stateText = "Running"
	}

	items := []pluginapi.MenuItem{
		pluginapi.NewSubMenu(
			fmt.Sprintf("%s  Rclone Watcher: %s", stateIcon, stateText),
			[]pluginapi.MenuItem{
				pluginapi.NewAction("↺  Trigger All Syncs", true, pluginapi.PluginAction(ActionTriggerAll)),
				pluginapi.NewAction("📁  Open Config Backups", true, pluginapi.PluginAction(ActionOpenConfigBackups)),
			},
		).WithKey("rclone_watcher_root"),
		pluginapi.Separator(),
	}

	if len(p.cfg.RcloneWatcher.Remotes) == 0 {
		items = append(items, pluginapi.NewLabel("No rclone remotes configured."))
	} else {
		for i := range p.cfg.RcloneWatcher.Remotes {
			remote := &p.cfg.RcloneWatcher.Remotes[i]
			if !watcher.IsRemoteEnabled(remote) {
				continue
			}
			items = append(items, p.buildRemoteMenu(remote, statuses))
		}
	}

	return items
}

func readSystemUptime() (time.Duration, error) {
	data, err := os.ReadFile("/proc/uptime")
	if err != nil {
		return 0, err
	}

	var seconds float64
	if _, err := fmt.Sscanf(string(data), "%f", &seconds); err != nil {
		return 0, err
	}
	return time.Duration(seconds * float64(time.Second)), nil
}

func (p *RclonePlugin) WidgetData() pluginapi.WidgetData {
	statuses := p.watcher.GetAllStatuses()
	now := time.Now()

	data := pluginapi.WidgetData{}
	bootGrace := false
	if p.systemUptime != nil {
		if uptime, err := p.systemUptime(); err == nil && uptime < syncWarningBootGrace {
			bootGrace = true
		}
	}

	if bootGrace {
		// A nil slice marshals as JSON null, but watchers requires every
		// MyToolbox array field to be an actual array.
		data[widgetKeyBlocked] = []string{}
	} else {
		data[widgetKeyBlocked] = lo.FilterMapToSlice(statuses, func(localPath string, status watcher.RemoteStatus) (string, bool) {
			if status.LastSync == nil || status.IsPaused || status.IsSyncing {
				return "", false
			}
			effectiveInterval := p.cfg.RcloneWatcher.PeriodicSyncInterval
			if remoteCfg := watcher.ConfigForPath(p.cfg, localPath); remoteCfg != nil && remoteCfg.Overrides.PeriodicSyncInterval != nil {
				effectiveInterval = *remoteCfg.Overrides.PeriodicSyncInterval
			}
			elapsed := now.Sub(*status.LastSync)
			return fmt.Sprintf("%s (%dm ago)", status.PathName, int(elapsed.Minutes())), elapsed > (effectiveInterval*2)+5*time.Minute
		})
	}

	// Only surface definitive failures. Transient retries ("Failing 1/5") stay
	// out of the widget; the tray icon already warns about those.
	remoteErrors := make([]string, 0)
	for _, status := range statuses {
		if !status.IsCriticalError || status.IsPaused || status.IsSyncing {
			continue
		}
		message := strings.TrimSpace(status.DisplayText)
		if message == "" {
			message = status.PathName + ": error"
		}
		remoteErrors = append(remoteErrors, message)
	}
	if len(remoteErrors) > 0 {
		slices.Sort(remoteErrors)
		data[widgetKeyRemoteErrors] = remoteErrors
	}

	remotes := make([]map[string]any, 0, len(p.cfg.RcloneWatcher.Remotes))
	for i := range p.cfg.RcloneWatcher.Remotes {
		remote := &p.cfg.RcloneWatcher.Remotes[i]
		if !watcher.IsRemoteEnabled(remote) {
			continue
		}
		st, ok := statuses[remote.LocalPath]
		if !ok {
			continue
		}

		latestFiles := p.watcher.GetLatestFiles(remote.LocalPath)
		if latestFiles == nil {
			// A nil slice marshals as null, but the widget reads this as a list.
			latestFiles = []types.FileChange{}
		}

		remotes = append(remotes, map[string]any{
			"name":         st.PathName,
			"local_path":   remote.LocalPath,
			"remote_path":  remote.RemotePath,
			"status":       st,
			"latest_files": latestFiles,
		})
	}
	data[widgetKeyRemotes] = remotes

	// Share links are written by the Dolphin plugin, outside the watcher
	// snapshot, so they are read on every refresh; no store means no links.
	data[widgetKeyLinks] = links.Records(p.cfg.LinksDir())

	return data
}

func (p *RclonePlugin) IconContribution() pluginapi.IconContribution {
	statuses := p.watcher.GetAllStatuses()

	combined := pluginapi.IconNormal
	for _, status := range statuses {
		if status.IsCriticalError || status.IsMarkerError {
			combined |= pluginapi.IconError
		}
		if status.IsPaused {
			combined |= pluginapi.IconPaused
		}
		if !status.IsCriticalError && !status.IsMarkerError {
			if status.HasLockError || status.NeedsResync || status.IsWarning {
				combined |= pluginapi.IconWarning
			}
		}
	}
	return combined
}

func (p *RclonePlugin) HandleAction(ctx context.Context, action string, payload string) {
	actionCtx := ctx
	if actionCtx == nil {
		actionCtx = p.context()
	}

	switch action {
	case ActionConnectAccount:
		p.handleConnectAccount(actionCtx, payload)

	case ActionTriggerAll:
		for i := range p.cfg.RcloneWatcher.Remotes {
			remote := &p.cfg.RcloneWatcher.Remotes[i]
			if watcher.IsRemoteEnabled(remote) {
				// QueueCommand never blocks: a full queue must not freeze the tray
				// thread while the watcher is busy shutting down or syncing.
				p.watcher.QueueCommand(watcher.QueuedCommand{CmdType: watcher.CmdBisync, LocalPath: remote.LocalPath, Force: true})
			}
		}

	case ActionOpenConfigBackups:
		omnitray.OpenInFileManager(watcher.GetRcloneConfigBackupDir())

	case ActionTrigger:
		p.watcher.QueueCommand(watcher.QueuedCommand{CmdType: watcher.CmdBisync, LocalPath: payload, Force: true})

	case ActionApproveDeletes:
		p.watcher.QueueCommand(watcher.QueuedCommand{
			CmdType: watcher.CmdBisync, LocalPath: payload, Force: true, BypassMaxDelete: true,
		})

	case ActionPause:
		p.watcher.SetPaused(payload, true)

	case ActionResume:
		p.watcher.SetPaused(payload, false)

	case ActionForceStop:
		p.watcher.ForceStopSync(payload)

	case ActionOpenLog:
		logFile := config.RcloneLogPath(p.cfg.LogDir, payload)
		if err := omnitray.OpenPath(logFile); err != nil {
			slog.Warn("Failed to open rclone log file", "path", logFile, "error", err)
		}

	case ActionFollowLog:
		logFile := config.RcloneLogPath(p.cfg.LogDir, payload)
		if err := os.MkdirAll(filepath.Dir(logFile), 0o750); err == nil {
			if _, err := os.Stat(logFile); os.IsNotExist(err) {
				_ = os.WriteFile(logFile, []byte{}, 0o600)
			}
		}
		cmd := fmt.Sprintf("tail -n 50 -F %s", omnitray.ShellQuote(logFile))
		if err := p.terminal.Run(cmd); err != nil {
			slog.Warn("Failed to open terminal for following log", "error", err)
		}

	case ActionReconnect:
		configPath := config.GetRcloneConfigPath(payload)
		remoteCfg := watcher.ConfigForPath(p.cfg, payload)
		if remoteCfg == nil {
			return
		}
		rootRemote := config.GetRootRemote(remoteCfg.RemotePath)
		cmdLine := fmt.Sprintf("rclone --config %s config reconnect %s:",
			omnitray.ShellQuote(configPath), omnitray.ShellQuote(rootRemote))
		if err := p.copyToClipboard(ctx, cmdLine); err != nil {
			slog.Warn("Failed to copy reconnect command to clipboard", "error", err)
		} else if time.Since(p.startTime) > 30*time.Second {
			omnitray.SendNotificationCustom("MyToolbox", "Reconnect command copied to clipboard! Run it in your terminal.", 0, 5*time.Second)
		}

	case ActionFixLock:
		p.watcher.FixLock(payload)

	case ActionGenerateMarker:
		remoteCfg := watcher.ConfigForPath(p.cfg, payload)
		if remoteCfg == nil {
			return
		}
		configPath := config.GetRcloneConfigPath(payload)
		markerPtr := p.watcher.GetMarkerFile(payload)
		if markerPtr == nil {
			slog.Warn("Cannot generate marker file: no marker configured for remote", "path", payload)
			return
		}
		markerName := *markerPtr
		name, err := config.InitMarkerFile(payload, remoteCfg.RemotePath, configPath, markerName)
		if err != nil {
			slog.Warn("Failed to generate marker file", "error", err)
			return
		}
		p.watcher.SetMarkerFile(payload, name)
		p.watcher.QueueCommand(watcher.QueuedCommand{CmdType: watcher.CmdBisync, LocalPath: payload, Force: true, Resync: true})

	case ActionResync:
		p.watcher.TriggerInitialResync(payload)

	case ActionViewLSJSON:
		cmd := p.watcher.GetLsjsonCommand(payload)
		if cmd != "" {
			if err := p.copyToClipboard(ctx, cmd); err != nil {
				slog.Warn("Failed to copy lsjson command to clipboard", "error", err)
			} else {
				omnitray.SendNotification("MyToolbox", "lsjson command copied to clipboard! Run it in your terminal.")
			}
		}

	case ActionFetchInfo:
		if lsjsonCmd, aboutCmd := p.watcher.GetLsjsonCommand(payload), p.watcher.GetAboutCommand(payload); lsjsonCmd != "" && aboutCmd != "" {
			fullCmd := fmt.Sprintf("%s && %s", lsjsonCmd, aboutCmd)
			if err := p.copyToClipboard(ctx, fullCmd); err != nil {
				slog.Warn("Failed to copy info command to clipboard", "error", err)
			} else {
				omnitray.SendNotification("MyToolbox", "Info command copied to clipboard! Run it in your terminal.")
			}
		} else {
			if remoteCfg := watcher.ConfigForPath(p.cfg, payload); remoteCfg != nil {
				p.watcher.QueueCommand(watcher.ForRemote(watcher.CmdAbout, remoteCfg))
				p.watcher.QueueCommand(watcher.ForRemote(watcher.CmdLsjson, remoteCfg))
			}
		}
	}
}

func (p *RclonePlugin) copyToClipboard(ctx context.Context, text string) error {
	if p.clipboard != nil {
		return p.clipboard(ctx, text)
	}
	return omnitray.CopyToClipboard(ctx, text)
}

func (p *RclonePlugin) handleConnectAccount(ctx context.Context, localPath string) {
	configPath := config.GetRcloneConfigPath(localPath)
	remoteCfg := watcher.ConfigForPath(p.cfg, localPath)
	if remoteCfg == nil {
		return
	}
	if err := os.MkdirAll(filepath.Dir(configPath), 0o750); err != nil {
		slog.Error("connect_account: failed to create config directory", "path", filepath.Dir(configPath), "error", err)
		return
	}
	cmdLine := fmt.Sprintf("rclone --config %s config",
		omnitray.ShellQuote(configPath))
	slog.Debug("connect_account: copying connect command", "command", cmdLine)
	if err := p.copyToClipboard(ctx, cmdLine); err != nil {
		slog.Warn("Failed to copy connect command to clipboard", "error", err)
	}
	remotePath := remoteCfg.RemotePath
	w := p.watcher
	go func() {
		ticker := time.NewTicker(connectAccountPoll)
		defer ticker.Stop()
		timeout := time.NewTimer(connectAccountTimeout)
		defer timeout.Stop()
		for {
			select {
			case <-ctx.Done():
				return
			case <-timeout.C:
				slog.Warn("connect_account: timed out waiting for config", "path", configPath)
				return
			case <-ticker.C:
				if _, err := os.Stat(configPath); err != nil {
					if !os.IsNotExist(err) {
						slog.Warn("connect_account: failed to stat config path", "path", configPath, "error", err)
					}
					continue
				}
				if err := os.MkdirAll(localPath, 0o750); err != nil {
					slog.Error("connect_account: failed to create local dir", "path", localPath, "error", err)
					return
				}
				markerNamePtr := w.GetMarkerFile(localPath)
				if markerNamePtr == nil {
					slog.Warn("connect_account: marker file name unavailable", "path", localPath)
					return
				}
				name, err := config.InitMarkerFile(localPath, remotePath, configPath, *markerNamePtr)
				if err != nil {
					slog.Warn("connect_account: could not init marker file", "error", err)
					return
				}
				slog.Debug("connect_account: marker file initialised", "name", name)
				w.SetMarkerFile(localPath, name)
				slog.Debug("connect_account: queuing initial --resync", "path", localPath)
				w.TriggerInitialResync(localPath)
				return
			}
		}
	}()
}

func (p *RclonePlugin) Run(ctx context.Context, update func()) {
	p.SetUpdateFunc(update)
	defer p.ClearUpdateFunc()

	p.runCtx.Store(&ctx)
	defer p.runCtx.Store(nil)

	watcherDone := make(chan struct{})
	go func() {
		p.watcher.Run(ctx, p.triggerCh)
		close(watcherDone)
	}()

	for {
		select {
		case <-ctx.Done():
			select {
			case <-watcherDone:
			case <-time.After(watcher.GracefulShutdownTimeout + 2*time.Second):
				slog.Warn("rclone watcher did not stop before plugin shutdown deadline")
			}
			return
		case <-p.statusRx:
			p.NotifyUpdate()
		}
	}
}

func (p *RclonePlugin) ShutdownTimeout() time.Duration {
	return watcher.GracefulShutdownTimeout + 5*time.Second
}

func (p *RclonePlugin) context() context.Context {
	if ptr := p.runCtx.Load(); ptr != nil {
		return *ptr
	}
	return context.Background()
}

func (p *RclonePlugin) SetNotificationCallback(cb watcher.NotificationCallback) {
	p.watcher.SetNotificationCallback(cb)
}

func (p *RclonePlugin) GetWatcher() *watcher.Watcher {
	return p.watcher
}
