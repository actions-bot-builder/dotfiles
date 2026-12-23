// OmniTray plugin for update checks and installs.

package updates

import (
	"context"
	"fmt"
	"log/slog"
	"maps"
	"os"
	"strings"
	"sync"
	"time"

	"github.com/actions-bot-builder/dotfiles/rclone-go/mytoolbox/config"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray"
	pluginapi "github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-plugin-api"
)

const (
	notifyActionInstall      = "install"
	notifyActionReleaseNotes = "release_notes"
	notifyActionSkip         = "skip"

	installLaunchCooldown = 3 * time.Second
)

// UpdatesPlugin checks configured software sources and dispatches interactive updates.
type UpdatesPlugin struct {
	pluginapi.BasePlugin

	cfg       *config.AppConfig
	items     []config.UpdateItem
	checker   *Checker
	statePath string

	mu           sync.RWMutex
	states       map[string]ItemState
	lastLaunched map[string]time.Time

	startupCheck sync.Once

	runTerminal func(bashCmd string) error
	openURL     func(url string) error
	sendNotify  func(title, body, icon string, urgency byte, timeout time.Duration, actions []omnitray.NotificationAction)
}

func NewUpdatesPlugin(cfg *config.AppConfig) *UpdatesPlugin {
	hostname, _ := os.Hostname()
	items := make([]config.UpdateItem, 0, len(cfg.Updates.Items))
	for _, item := range cfg.Updates.Items {
		if item.AppliesTo(hostname) {
			items = append(items, item)
		}
	}

	statePath := defaultStatePath()
	states, err := loadPersistedState(statePath)
	if err != nil {
		slog.Warn("Updates: failed to load persisted state", "path", statePath, "error", err)
	}

	return &UpdatesPlugin{
		cfg:          cfg,
		items:        items,
		checker:      NewChecker(cfg.DotfilesWatcher.RepoPath, nil),
		statePath:    statePath,
		states:       states,
		lastLaunched: make(map[string]time.Time),
		runTerminal:  omnitray.RunTerminal,
		openURL:      omnitray.OpenURL,
		sendNotify:   omnitray.SendNotificationWithActions,
	}
}

func (p *UpdatesPlugin) ID() string { return "updates" }

func (p *UpdatesPlugin) IconContribution() pluginapi.IconContribution {
	return pluginapi.IconNormal
}

func (p *UpdatesPlugin) WidgetData() pluginapi.WidgetData {
	return nil
}

func (p *UpdatesPlugin) ShutdownTimeout() time.Duration {
	return 15 * time.Second
}

func (p *UpdatesPlugin) MenuItems() []pluginapi.MenuItem {
	if !p.cfg.Updates.Enabled || len(p.items) == 0 {
		return nil
	}

	items := make([]pluginapi.MenuItem, 0)
	p.mu.RLock()
	for _, item := range p.items {
		st := p.states[item.Name]
		if st.LastError != "" {
			items = append(items, pluginapi.NewLabel(fmt.Sprintf("⚠  %s: %s", item.Name, st.LastError)))
		}
	}
	p.mu.RUnlock()

	if len(items) == 0 {
		return nil
	}
	return []pluginapi.MenuItem{
		pluginapi.NewSubMenu(fmt.Sprintf("⚠  Updates: %d failure(s)", len(items)), items).WithKey("updates_failures"),
	}
}

func (p *UpdatesPlugin) HandleAction(context.Context, string, string) {}

func (p *UpdatesPlugin) Run(ctx context.Context, update func()) {
	if !p.cfg.Updates.Enabled || len(p.items) == 0 {
		<-ctx.Done()
		return
	}

	p.SetUpdateFunc(update)
	defer p.ClearUpdateFunc()
	p.checkOnce(ctx)
	<-ctx.Done()
}

func (p *UpdatesPlugin) checkOnce(ctx context.Context) {
	p.startupCheck.Do(func() {
		p.check(ctx)
	})
}

func (p *UpdatesPlugin) check(ctx context.Context) {
	results := p.checker.CheckAll(ctx, p.items)

	type pendingToast struct {
		item  config.UpdateItem
		state ItemState
	}
	var toasts []pendingToast
	var failures []string

	p.mu.Lock()
	for _, item := range p.items {
		res, ok := results[item.Name]
		if !ok {
			continue
		}
		st := p.states[item.Name]
		st.LastError = ""
		if res.Err != nil {
			if isPermanentCheckFailure(res.Err) {
				st.LastError = res.Err.Error()
				failures = append(failures, item.Name)
			}
			if res.InstalledVersion != "" {
				st.InstalledVersion = res.InstalledVersion
			}
			p.states[item.Name] = st
			continue
		}

		st.LastError = ""
		st.InstalledVersion = res.InstalledVersion
		st.LatestVersion = res.LatestVersion
		st.ReleaseURL = res.ReleaseURL
		updateAvailable := ShouldNotify(res.InstalledVersion, res.LatestVersion, item.Policy)

		if updateAvailable && st.LatestVersion != st.SkippedVersion {
			toasts = append(toasts, pendingToast{item: item, state: st})
		}
		p.states[item.Name] = st
	}
	statesCopy := maps.Clone(p.states)
	p.mu.Unlock()

	if err := savePersistedState(p.statePath, statesCopy); err != nil {
		slog.Warn("Updates: failed to save state", "path", p.statePath, "error", err)
	}

	p.NotifyUpdate()
	for _, toast := range toasts {
		p.notifyUpdate(toast.item, toast.state)
	}
	if len(failures) > 0 {
		p.notifyCheckFailures(failures)
	}
}

func (p *UpdatesPlugin) notifyUpdate(item config.UpdateItem, st ItemState) {
	if p.sendNotify == nil {
		return
	}
	latestDisplay := displayVersion(st.LatestVersion)
	title := "Update available: " + item.Name
	body := fmt.Sprintf("%s → %s (%s)", displayVersion(st.InstalledVersion), latestDisplay, item.Policy)

	actions := []omnitray.NotificationAction{
		{
			Key:   notifyActionInstall,
			Label: "Install in Terminal",
			OnClick: func() {
				p.installItem(item.Name)
			},
		},
	}
	if st.ReleaseURL != "" && p.openURL != nil {
		url := st.ReleaseURL
		actions = append(actions, omnitray.NotificationAction{
			Key:   notifyActionReleaseNotes,
			Label: "Release Notes",
			OnClick: func() {
				if err := p.openURL(url); err != nil {
					slog.Warn("Updates: failed to open release notes", "url", url, "error", err)
				}
			},
		})
	}
	actions = append(actions, omnitray.NotificationAction{
		Key:   notifyActionSkip,
		Label: "Skip " + latestDisplay,
		OnClick: func() {
			p.skipItem(item.Name)
		},
	})

	// Critical urgency
	p.sendNotify(title, body, "system-software-update", 2, 0, actions)
}

func (p *UpdatesPlugin) notifyCheckFailures(failedNames []string) {
	if p.sendNotify == nil {
		return
	}
	body := fmt.Sprintf("%d update source(s) need attention: %s. See the tray menu for details.", len(failedNames), strings.Join(failedNames, ", "))
	p.sendNotify("Update checks need attention", body, "dialog-warning", 1, 0, nil)
}

func (p *UpdatesPlugin) installItem(name string) {
	item, ok := p.itemByName(name)
	if !ok {
		return
	}

	p.mu.Lock()
	now := time.Now()
	if last, exists := p.lastLaunched[name]; exists && now.Sub(last) < installLaunchCooldown {
		p.mu.Unlock()
		return
	}
	p.lastLaunched[name] = now
	st := p.states[name]
	p.mu.Unlock()

	script := buildTerminalScript(item, st.InstalledVersion, st.LatestVersion)
	if err := p.runTerminal(script); err != nil {
		slog.Warn("Updates: failed to launch terminal updater", "item", name, "error", err)
	}
}

func (p *UpdatesPlugin) skipItem(name string) {
	p.mu.Lock()
	st, ok := p.states[name]
	if !ok || st.LatestVersion == "" {
		p.mu.Unlock()
		return
	}
	st.SkippedVersion = st.LatestVersion
	p.states[name] = st
	statesCopy := maps.Clone(p.states)
	p.mu.Unlock()

	if err := savePersistedState(p.statePath, statesCopy); err != nil {
		slog.Warn("Updates: failed to save skipped version", "item", name, "error", err)
	}
}

func (p *UpdatesPlugin) itemByName(name string) (config.UpdateItem, bool) {
	for _, item := range p.items {
		if item.Name == name {
			return item, true
		}
	}
	return config.UpdateItem{}, false
}

const shortSHALength = 7

func displayVersion(v string) string {
	trimmed := strings.TrimSpace(v)
	if trimmed == "" {
		return "unknown"
	}
	if algo, digest, ok := strings.Cut(trimmed, ":"); ok && isHexDigest(digest) && len(digest) > shortSHALength {
		return algo + ":" + digest[:shortSHALength] + "…"
	}
	return trimmed
}

func isHexDigest(s string) bool {
	if len(s) < 16 {
		return false
	}
	for i := range len(s) {
		c := s[i]
		isHex := (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')
		if !isHex {
			return false
		}
	}
	return true
}
