// OmniTray plugin for the Telegram filter monitor.

package telegramfilter

import (
	"context"
	"fmt"
	"strings"
	"sync"
	"time"

	"github.com/actions-bot-builder/dotfiles/rclone-go/mytoolbox/config"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray"
	pluginapi "github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-plugin-api"
)

// Plugin is the OmniTray plugin for public Telegram channel keyword filtering.
type Plugin struct {
	pluginapi.BasePlugin
	cfg     *config.AppConfig
	monitor *Monitor
	mu      sync.RWMutex
	state   pluginState
}

type pluginState struct {
	status        MonitorStatus
	lastCheck     *time.Time
	matches       []Post
	enabled       bool
	sender        bool
	configEnabled bool
}

type pluginAction string

const (
	actionToggle     pluginAction = "toggle"
	actionOpenConfig pluginAction = "open_config"
	widgetKeyFilter               = "telegram_filter"
)

func NewPlugin(cfg *config.AppConfig) *Plugin {
	monitor := NewMonitor(cfg)
	return &Plugin{
		cfg:     cfg,
		monitor: monitor,
		state: pluginState{
			status:        statusInitializing,
			sender:        monitor.IsSender(),
			enabled:       monitor.Enabled(),
			configEnabled: monitor.ConfigEnabled(),
		},
	}
}

func (p *Plugin) ID() string { return string(widgetKeyFilter) }

func (p *Plugin) MenuItems() []pluginapi.MenuItem {
	p.mu.RLock()
	state := p.state
	p.mu.RUnlock()

	if !state.configEnabled {
		return nil
	}

	title := p.title(state)
	var sub []pluginapi.MenuItem

	toggleLabel := "▶  Enable Filter"
	if state.enabled {
		toggleLabel = "⏹  Disable Filter"
	}
	sub = append(sub, pluginapi.NewAction(toggleLabel, true, pluginapi.PluginAction(string(actionToggle))))
	sub = append(sub, pluginapi.Separator())
	sub = append(sub, pluginapi.NewAction("📄  Open config file", true, pluginapi.PluginAction(string(actionOpenConfig))))

	if len(state.matches) > 0 {
		sub = append(sub, pluginapi.Separator())
		sub = append(sub, pluginapi.NewLabel("🔎  Recent matches:").WithKey("telegram_filter_matches_label"))
		for _, post := range state.matches {
			sub = append(sub, pluginapi.NewAction(
				fmt.Sprintf("🔗  %s: %s", post.Channel, matchSummary(post.Text)),
				true,
				pluginapi.OpenURL(post.URL),
			))
		}
	}

	return []pluginapi.MenuItem{pluginapi.NewSubMenu(title, sub).WithKey("telegram_filter_root")}
}

func (p *Plugin) title(state pluginState) string {
	if !state.sender {
		if master := p.monitor.MasterNode(); master != "" && master != p.monitor.hostname {
			return fmt.Sprintf("💤  Telegram Filter: %s (master: %s)", statusStandby, master)
		}
		return fmt.Sprintf("💤  Telegram Filter: %s", statusStandby)
	}

	displayStatus := string(state.status)
	if state.status == statusOK && state.lastCheck != nil {
		displayStatus = fmt.Sprintf("%s (%s)", statusOK, state.lastCheck.Local().Format(time.TimeOnly))
	}
	icon := "○"
	if state.enabled && state.status == statusOK {
		icon = "●"
	}
	return fmt.Sprintf("%s  Telegram Filter: %s", icon, displayStatus)
}

func matchSummary(text string) string {
	summary := strings.Join(strings.Fields(text), " ")
	runes := []rune(summary)
	if len(runes) > 60 {
		return string(runes[:57]) + "..."
	}
	return summary
}

func (p *Plugin) IconContribution() pluginapi.IconContribution {
	return pluginapi.IconNormal
}

func (p *Plugin) WidgetData() pluginapi.WidgetData { return nil }

func (p *Plugin) HandleAction(ctx context.Context, action string, payload string) {
	_ = payload
	switch pluginAction(action) {
	case actionToggle:
		p.monitor.Toggle(ctx)
	case actionOpenConfig:
		_ = omnitray.OpenPath(config.DefaultConfigPath())
	}
}

func (p *Plugin) Run(ctx context.Context, update func()) {
	p.SetUpdateFunc(update)
	defer p.ClearUpdateFunc()

	go p.monitor.Run(ctx)

	for {
		select {
		case <-ctx.Done():
			return
		case <-p.monitor.StatusCh:
			p.mu.Lock()
			p.state.status = p.monitor.CurrentStatus()
			p.state.lastCheck = p.monitor.LastCheckTime()
			p.state.matches = p.monitor.RecentMatches()
			p.state.enabled = p.monitor.Enabled()
			p.state.sender = p.monitor.IsSender()
			p.state.configEnabled = p.monitor.ConfigEnabled()
			p.mu.Unlock()
			p.NotifyUpdate()
		}
	}
}

func (p *Plugin) ShutdownTimeout() time.Duration {
	return 30 * time.Second
}
