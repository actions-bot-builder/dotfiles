// OmniTray plugin for the dotfiles auto-sync watcher.

package dotfiles

import (
	"context"
	"errors"
	"fmt"
	"log/slog"
	"path/filepath"
	"strings"
	"sync"
	"time"

	"github.com/actions-bot-builder/dotfiles/rclone-go/mytoolbox/config"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray"
	pluginapi "github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-plugin-api"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/types"
	"github.com/samber/lo"
)

type DotfilesPlugin struct {
	pluginapi.BasePlugin
	watcher *Watcher
	cfg     *config.AppConfig
	mu      sync.RWMutex
	state   dotfilesPluginState
	notify  func(title, body string)
}

type dotfilesPluginState struct {
	status            DotfilesStatus
	paused            bool
	files             []types.FileChange
	lastSync          *time.Time
	lastError         string
	consecutiveErrors uint32
	gitignoreCache    map[string][]string
}

type DotfilesAction string

const (
	actionForceSync    = "force_sync"
	actionOpenTerminal = "open_terminal"
	actionOpenLog      = "open_log"
	actionPause        = "pause"
	actionResume       = "resume"

	widgetKeyDotfilesError    = "dotfiles_error"
	widgetKeyDotfilesStatus   = "dotfiles_status"
	widgetKeyDotfilesLastSync = "dotfiles_last_sync"
	widgetKeyDotfilesPaused   = "dotfiles_paused"
	notifyTitleSyncError      = "Dotfiles Sync Error"
)

func NewDotfilesPlugin(cfg *config.AppConfig) *DotfilesPlugin {
	watcher := newWatcher(cfg.DotfilesWatcher.RepoPath, defaultPauseStatePath())
	p := &DotfilesPlugin{
		watcher: watcher,
		cfg:     cfg,
		state: dotfilesPluginState{
			status:         watcher.CurrentStatus(),
			paused:         watcher.IsPaused(),
			gitignoreCache: make(map[string][]string),
		},
		notify: omnitray.SendNotification,
	}
	watcher.SetOnSyncError(p.notifySyncError)
	return p
}

func (p *DotfilesPlugin) notifySyncError(err error) {
	if isTransientError(err) {
		return
	}
	p.mu.RLock()
	notifyFn := p.notify
	p.mu.RUnlock()
	if notifyFn != nil {
		notifyFn(notifyTitleSyncError, err.Error())
	}
}

func (p *DotfilesPlugin) SetNotifyFunc(fn func(title, body string)) {
	p.mu.Lock()
	defer p.mu.Unlock()
	p.notify = fn
}

func (p *DotfilesPlugin) ID() string { return "dotfiles" }

func (p *DotfilesPlugin) MenuItems() []pluginapi.MenuItem {
	if !p.cfg.DotfilesWatcher.Enabled {
		return nil
	}

	p.mu.RLock()
	status := p.state.status
	isPaused := p.state.paused
	files := p.state.files
	lastSync := p.state.lastSync
	lastError := p.state.lastError
	p.mu.RUnlock()

	statusIcon := "○"
	switch {
	case status == dotfilesStatusSynced || status == dotfilesStatusWatching:
		statusIcon = "●"
	case strings.HasPrefix(string(status), dotfilesErrorPrefix):
		statusIcon = "✗"
	case status == dotfilesStatusSyncing:
		statusIcon = "↺"
	case isPaused:
		statusIcon = "⏸"
	}

	title := fmt.Sprintf("%s  Dotfiles: %s", statusIcon, status)
	if lastSync != nil && lastError == "" {
		title += fmt.Sprintf(" (%s)", lastSync.Local().Format(time.TimeOnly))
	}

	var sub []pluginapi.MenuItem

	if lastError != "" {
		sub = append(sub, pluginapi.NewLabel(fmt.Sprintf("⚠  Last error: %s", lastError)))
	}
	if lastSync != nil {
		sub = append(sub, pluginapi.NewLabel(
			fmt.Sprintf("✓  Last sync: %s", lastSync.Local().Format("02-01 15:04:05"))))
	}

	sub = append(sub, pluginapi.Separator())

	if isPaused {
		sub = append(sub, pluginapi.NewAction("▶  Resume", true, pluginapi.PluginAction(actionResume)))
	} else {
		sub = append(sub, pluginapi.NewAction("⏸  Pause", true, pluginapi.PluginAction(actionPause)))
	}
	sub = append(sub,
		pluginapi.NewAction("↺  Force Sync", !isPaused, pluginapi.PluginAction(actionForceSync)),
		pluginapi.NewAction("🖥  Open Terminal", true, pluginapi.PluginAction(actionOpenTerminal)),
		pluginapi.NewAction("📋  Open log file", true, pluginapi.PluginAction(actionOpenLog)),
	)

	if len(files) > 0 {
		repoPath := p.cfg.DotfilesWatcher.RepoPath
		var fileItems []pluginapi.MenuItem
		for _, f := range files {
			path := strings.TrimSpace(f.Path)
			if path == "" {
				continue
			}
			isMachineSpec := strings.HasPrefix(path, ".machine-specific")
			isIgnored := !isMachineSpec && p.isGitignored(repoPath, path)

			indicator := ""
			switch f.Status {
			case types.StatusAdded:
				indicator = "+ "
			case types.StatusDeleted:
				indicator = "- "
			case types.StatusModified:
				indicator = "~ "
			}

			label := indicator + path
			if isMachineSpec {
				label += " (Machine spec.)"
			} else if isIgnored {
				label += " (Ignored)"
			}

			fullPath := filepath.Join(repoPath, path)
			fileItems = append(fileItems, pluginapi.NewAction(label, true,
				pluginapi.OpenInFileManager(fullPath)))
		}
		sub = append(sub, pluginapi.NewSubMenu("📁  Latest Files", fileItems).WithKey("dotfiles_latest"))
	}

	return []pluginapi.MenuItem{pluginapi.NewSubMenu(title, sub).WithKey("dotfiles_root")}
}

// definitiveError returns the current error only when it is a real failure, not
// a transient hiccup: non-transient errors count immediately, transient ones
// only past the error threshold (mirroring the tray icon policy).
func (p *DotfilesPlugin) definitiveError() string {
	p.mu.RLock()
	status := p.state.status
	lastError := p.state.lastError
	consecutiveErrors := p.state.consecutiveErrors
	p.mu.RUnlock()

	var errStr string
	switch {
	case lastError != "":
		errStr = lastError
	case strings.HasPrefix(string(status), dotfilesErrorPrefix):
		errStr = string(status)
	default:
		return ""
	}

	if !isTransientError(errors.New(errStr)) {
		return errStr
	}

	threshold := defaultErrorThreshold
	if p.watcher != nil {
		threshold = p.watcher.ErrorThreshold()
	}
	if consecutiveErrors >= threshold {
		return errStr
	}
	return ""
}

func (p *DotfilesPlugin) IconContribution() pluginapi.IconContribution {
	if !p.cfg.DotfilesWatcher.Enabled {
		return pluginapi.IconNormal
	}

	contribution := pluginapi.IconNormal
	if p.watcher.IsPaused() {
		contribution |= pluginapi.IconPaused
	}
	if p.definitiveError() != "" {
		contribution |= pluginapi.IconError
	}
	return contribution
}

// WidgetData reports the sync state the plasmoid shows above everything else.
// The last-sync field is always a string so the widget never has to guess.
func (p *DotfilesPlugin) WidgetData() pluginapi.WidgetData {
	if !p.cfg.DotfilesWatcher.Enabled {
		return nil
	}

	p.mu.RLock()
	status := p.state.status
	paused := p.state.paused
	lastSync := p.state.lastSync
	p.mu.RUnlock()

	data := pluginapi.WidgetData{
		widgetKeyDotfilesStatus:   string(status),
		widgetKeyDotfilesLastSync: "",
		widgetKeyDotfilesPaused:   paused,
	}
	if lastSync != nil {
		data[widgetKeyDotfilesLastSync] = lastSync.Local().Format(time.RFC3339)
	}
	if errStr := p.definitiveError(); errStr != "" {
		data[widgetKeyDotfilesError] = errStr
	}
	return data
}

func (p *DotfilesPlugin) HandleAction(_ context.Context, action string, payload string) {
	_ = payload
	switch DotfilesAction(action) {
	case actionPause:
		p.watcher.SetPaused(true)
	case actionResume:
		p.watcher.SetPaused(false)
	case actionForceSync:
		p.watcher.ForceSync()
	case actionOpenTerminal:
		repo := p.cfg.DotfilesWatcher.RepoPath
		cmd := fmt.Sprintf("cd %s && echo '=== Git Status ===' && git status && echo; read -p 'Press Enter...'",
			omnitray.ShellQuote(repo))
		if err := omnitray.RunTerminal(cmd); err != nil {
			return
		}
	case actionOpenLog:
		if err := omnitray.OpenPath(dotfilesRebaseLogPath()); err != nil {
			return
		}
	}
}

func (p *DotfilesPlugin) Run(ctx context.Context, update func()) {
	if !p.cfg.DotfilesWatcher.Enabled {
		<-ctx.Done()
		return
	}

	p.SetUpdateFunc(update)
	defer p.ClearUpdateFunc()

	if p.watcher.OnSyncError == nil {
		p.watcher.SetOnSyncError(p.notifySyncError)
	}

	watcherDone := make(chan struct{})
	go func() {
		defer close(watcherDone)
		p.watcher.Run(ctx)
	}()

	for {
		select {
		case <-ctx.Done():
			// The watcher flushes uncommitted and unpushed work after ctx.Done.
			// Returning first let the process die mid-commit, stranding
			// .git/index.lock and .git/rebase-merge for the next start.
			select {
			case <-watcherDone:
			case <-time.After(p.ShutdownTimeout() - 2*time.Second):
				slog.Warn("DotfilesWatcher: shutdown flush did not finish before the plugin deadline")
			}
			return
		case <-p.watcher.StatusCh:
			gitignore := p.watcher.GitignorePatterns()
			p.mu.Lock()
			p.state.status = p.watcher.CurrentStatus()
			p.state.files = p.watcher.LatestFiles()
			if len(gitignore) > 0 {
				p.state.gitignoreCache[p.cfg.DotfilesWatcher.RepoPath] = gitignore
			}
			p.state.lastSync = p.watcher.LastSyncTime()
			p.state.lastError = p.watcher.LastError()
			p.state.consecutiveErrors = p.watcher.ConsecutiveErrors()
			p.state.paused = p.watcher.IsPaused()
			p.mu.Unlock()
			p.NotifyUpdate()
		}
	}
}

func (p *DotfilesPlugin) ShutdownTimeout() time.Duration {
	return 30 * time.Second
}

func (p *DotfilesPlugin) GetWatcher() *Watcher {
	return p.watcher
}

func (p *DotfilesPlugin) isGitignored(repoPath, filePath string) bool {
	p.mu.RLock()
	defer p.mu.RUnlock()
	return lo.ContainsBy(p.state.gitignoreCache[repoPath], func(pattern string) bool {
		return strings.Contains(filePath, pattern)
	})
}
