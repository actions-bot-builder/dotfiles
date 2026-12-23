// OmniTray plugin for scraping L4D2 servers.

package l4d2

import (
	"context"
	"fmt"
	"sort"
	"strings"
	"sync"
	"time"

	toolboxconfig "github.com/actions-bot-builder/dotfiles/rclone-go/mytoolbox/config"
	pluginapi "github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-plugin-api"
)

// L4D2Plugin implements pluginapi.TrayPlugin for L4D2 server monitoring.
type L4D2Plugin struct {
	pluginapi.BasePlugin
	scraper *Scraper
	mu      sync.RWMutex
	state   l4d2PluginState
}

type l4d2PluginState struct {
	status    ScraperStatus
	lastCheck *time.Time
	servers   map[string]Server
	enabled   bool
}

type L4D2Action string

const (
	actionToggle       = "toggle"
	widgetKeyL4D2      = "l4d2"
	widgetKeyL4D2Check = "l4d2_last_check"
)

func NewL4D2Plugin(configs ...*toolboxconfig.AppConfig) *L4D2Plugin {
	scraperConfig := Config{}
	if len(configs) > 0 && configs[0] != nil {
		scraperConfig = configs[0].L4D2
	}
	scraper := NewScraper(scraperConfig)
	return &L4D2Plugin{
		scraper: scraper,
		state: l4d2PluginState{
			status:  scraperStatusInitializing,
			servers: make(map[string]Server),
		},
	}
}

func (p *L4D2Plugin) ID() string { return "l4d2" }

func (p *L4D2Plugin) MenuItems() []pluginapi.MenuItem {
	p.mu.RLock()
	state := p.state
	p.mu.RUnlock()

	enabled := state.enabled
	displayStatus := string(state.status)
	if state.status == scraperStatusOK && state.lastCheck != nil {
		displayStatus = fmt.Sprintf("%s (%s)", scraperStatusOK, state.lastCheck.Local().Format(time.TimeOnly))
	}

	statusIcon := "○"
	if enabled {
		statusIcon = "●"
	}
	title := fmt.Sprintf("%s  L4D2: %s", statusIcon, displayStatus)
	if enabled && len(state.servers) > 0 {
		title += fmt.Sprintf(" (%d online)", len(state.servers))
	}

	var sub []pluginapi.MenuItem
	toggleLabel := "▶  Enable Scraper"
	if enabled {
		toggleLabel = "⏹  Disable Scraper"
	}
	sub = append(sub, pluginapi.NewAction(toggleLabel, true, pluginapi.PluginAction(actionToggle)))

	if enabled && len(state.servers) > 0 {
		sub = append(sub, pluginapi.Separator())
		sub = append(sub, pluginapi.NewLabel("🎮  Online Servers:").WithKey("l4d2_servers_label"))
		for _, srv := range orderedServers(state.servers) {
			sub = append(sub, pluginapi.NewAction(
				fmt.Sprintf("🌐  %s: %s (%d online)", srv.Name, srv.MapName, srv.PlayerCount),
				true,
				pluginapi.OpenURL(srv.URL),
			))
		}
	}

	return []pluginapi.MenuItem{pluginapi.NewSubMenu(title, sub).WithKey("l4d2_root")}
}

func (p *L4D2Plugin) IconContribution() pluginapi.IconContribution {
	return pluginapi.IconNormal
}

func (p *L4D2Plugin) WidgetData() pluginapi.WidgetData {
	p.mu.RLock()
	defer p.mu.RUnlock()

	// Do not emit any L4D2 keys while the scraper is disabled: the widget
	// treats the presence of "l4d2" as the signal to render the section.
	if !p.state.enabled {
		return pluginapi.WidgetData{}
	}

	list := make([]map[string]any, 0, len(p.state.servers))
	for _, srv := range orderedWidgetServers(p.state.servers) {
		list = append(list, map[string]any{
			"name":      srv.Name,
			"map":       srv.MapName,
			"players":   srv.PlayerCount,
			"ip":        srv.IP,
			"port":      srv.Port,
			"highlight": srv.Highlight,
		})
	}

	data := pluginapi.WidgetData{widgetKeyL4D2: list}
	if p.state.lastCheck != nil {
		data[widgetKeyL4D2Check] = p.state.lastCheck.Local().Format(time.RFC3339)
	}
	return data
}

func orderedServers(servers map[string]Server) []Server {
	ordered := make([]Server, 0, len(servers))
	for _, server := range servers {
		ordered = append(ordered, server)
	}
	sort.Slice(ordered, func(i, j int) bool {
		left, right := ordered[i], ordered[j]
		if mapOrder := strings.Compare(strings.ToLower(left.MapName), strings.ToLower(right.MapName)); mapOrder != 0 {
			return mapOrder < 0
		}
		return strings.Compare(strings.ToLower(left.Name), strings.ToLower(right.Name)) < 0
	})
	return ordered
}

func orderedWidgetServers(servers map[string]Server) []Server {
	ordered := make([]Server, 0, len(servers))
	for _, server := range servers {
		ordered = append(ordered, server)
	}
	sort.Slice(ordered, func(i, j int) bool {
		left, right := ordered[i], ordered[j]
		if left.Highlight != right.Highlight {
			return left.Highlight
		}
		if nameOrder := strings.Compare(strings.ToLower(left.Name), strings.ToLower(right.Name)); nameOrder != 0 {
			return nameOrder < 0
		}
		return strings.Compare(left.URL, right.URL) < 0
	})
	return ordered
}

func (p *L4D2Plugin) HandleAction(ctx context.Context, action string, payload string) {
	_ = payload
	if L4D2Action(action) == actionToggle {
		p.scraper.Toggle(ctx)
	}
}

func (p *L4D2Plugin) Run(ctx context.Context, update func()) {
	p.SetUpdateFunc(update)
	defer p.ClearUpdateFunc()

	go p.scraper.Run(ctx)

	for {
		select {
		case <-ctx.Done():
			return
		case <-p.scraper.StatusCh:
			enabled := p.scraper.Enabled()
			var servers map[string]Server
			if enabled {
				servers = p.scraper.Servers()
			}
			p.mu.Lock()
			p.state.status = p.scraper.CurrentStatus()
			p.state.lastCheck = p.scraper.LastCheckTime()
			p.state.servers = servers
			p.state.enabled = enabled
			p.mu.Unlock()
			p.NotifyUpdate()
		}
	}
}

func (p *L4D2Plugin) ShutdownTimeout() time.Duration {
	return 30 * time.Second
}
