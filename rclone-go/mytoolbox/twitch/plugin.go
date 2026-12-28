// OmniTray plugin for Twitch stream monitoring.

package twitch

import (
	"context"
	"fmt"
	"maps"
	"sort"
	"sync"
	"time"

	"github.com/cdfmlr/ellipsis"
	"github.com/actions-bot-builder/dotfiles/rclone-go/mytoolbox/config"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray"
	pluginapi "github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-plugin-api"
)

// TwitchPlugin is the Twitch stream monitoring tray plugin.
type TwitchPlugin struct {
	pluginapi.BasePlugin
	notifier   *Notifier
	cfg        *config.AppConfig
	mu         sync.RWMutex
	state      twitchPluginState
	notifyFunc func(title, body, iconPath string, url *string)
}

type twitchPluginState struct {
	status    NotifierStatus
	lastCheck *time.Time
	streams   map[string]Stream
	enabled   bool
}

type TwitchAction string

const (
	actionOpenConfig = "open_config"
	actionToggle     = "toggle"

	widgetKeyStreams = "twitch_streams"
)

func NewTwitchPlugin(cfg *config.AppConfig) *TwitchPlugin {
	notifier := NewNotifier(cfg)
	return &TwitchPlugin{
		notifier:   notifier,
		cfg:        cfg,
		notifyFunc: omnitray.SendNotificationWithIcon,
		state: twitchPluginState{
			status:  notifierStatusInitializing,
			streams: make(map[string]Stream),
		},
	}
}

func (p *TwitchPlugin) ID() string { return "twitch" }

func (p *TwitchPlugin) MenuItems() []pluginapi.MenuItem {
	if !p.cfg.TwitchNotifier.Enabled {
		return nil
	}

	p.mu.RLock()
	state := p.state
	p.mu.RUnlock()

	displayStatus := string(state.status)
	if state.status == notifierStatusOK && state.lastCheck != nil {
		displayStatus = fmt.Sprintf("%s (%s)", notifierStatusOK, state.lastCheck.Local().Format(time.TimeOnly))
	}

	statusIcon := "○"
	if state.enabled && state.status == notifierStatusOK {
		statusIcon = "●"
	} else if state.enabled && len(state.streams) > 0 {
		statusIcon = "🟣"
	}
	title := fmt.Sprintf("%s  Twitch: %s", statusIcon, displayStatus)
	if state.enabled && len(state.streams) > 0 {
		title += fmt.Sprintf(" (%d live)", len(state.streams))
	}

	var sub []pluginapi.MenuItem
	toggleLabel := "▶  Enable Notifier"
	if state.enabled {
		toggleLabel = "⏹  Disable Notifier"
	}
	sub = append(sub, pluginapi.NewAction(toggleLabel, true, pluginapi.PluginAction(actionToggle)))
	sub = append(sub, pluginapi.Separator())
	sub = append(sub, pluginapi.NewAction("📄  Open config file", true, pluginapi.PluginAction(actionOpenConfig)))

	if state.enabled && len(state.streams) > 0 {
		sub = append(sub, pluginapi.Separator())
		sub = append(sub, pluginapi.NewLabel("🟣  Live Channels:").WithKey("twitch_live_label"))
		for login, stream := range state.streams {
			url := fmt.Sprintf("https://www.twitch.tv/%s", login)
			label := fmt.Sprintf("▶  %s: %s", stream.UserName, ellipsis.Ending(stream.Title, 25))
			sub = append(sub, pluginapi.NewAction(label, true, pluginapi.OpenURL(url)))
		}
	}

	return []pluginapi.MenuItem{pluginapi.NewSubMenu(title, sub).WithKey("twitch_root")}
}

func (p *TwitchPlugin) IconContribution() pluginapi.IconContribution {
	return pluginapi.IconNormal
}

// WidgetData exposes the live channels so the plasmoid can draw their avatars.
// Only the login, display name, stream title, category and avatar URL leave the
// plugin.
func (p *TwitchPlugin) WidgetData() pluginapi.WidgetData {
	if !p.cfg.TwitchNotifier.Enabled {
		return nil
	}

	p.mu.RLock()
	streams := maps.Clone(p.state.streams)
	p.mu.RUnlock()

	items := make([]map[string]string, 0, len(streams))
	for login, stream := range streams {
		items = append(items, map[string]string{
			"login":      login,
			"name":       stream.UserName,
			"title":      stream.Title,
			"category":   stream.Category,
			"avatar_url": stream.AvatarURL,
		})
	}
	sort.Slice(items, func(i, j int) bool { return items[i]["login"] < items[j]["login"] })
	return pluginapi.WidgetData{widgetKeyStreams: items}
}

func (p *TwitchPlugin) HandleAction(ctx context.Context, action string, payload string) {
	_ = payload
	switch TwitchAction(action) {
	case actionToggle:
		p.notifier.Toggle(ctx)
	case actionOpenConfig:
		cfgPath := config.DefaultConfigPath()
		if err := omnitray.OpenPath(cfgPath); err != nil {
			return
		}
	}
}

func (p *TwitchPlugin) Run(ctx context.Context, update func()) {
	p.SetUpdateFunc(update)
	defer p.ClearUpdateFunc()

	p.notifier.OnNotification = func(title, body, iconPath, channel, _ string) {
		p.notifyWithIcon(title, body, iconPath, fmt.Sprintf("https://www.twitch.tv/%s", channel))
	}
	p.notifier.OnPastNotification = func(title, body, iconPath, _, vodURL, _ string) {
		p.notifyWithIcon(title, body, iconPath, vodURL)
	}

	go p.notifier.Run(ctx)

	for {
		select {
		case <-ctx.Done():
			return
		case <-p.notifier.StatusCh:
			streams := p.notifier.LiveStreams()
			enabled := p.notifier.Enabled()
			p.mu.Lock()
			p.state.status = p.notifier.CurrentStatus()
			p.state.lastCheck = p.notifier.LastCheckTime()
			p.state.streams = streams
			p.state.enabled = enabled
			p.mu.Unlock()
			p.NotifyUpdate()
		}
	}
}

func (p *TwitchPlugin) notifyWithIcon(title, body, iconPath, url string) {
	var target *string
	if url != "" {
		target = &url
	}
	if p.notifyFunc != nil {
		p.notifyFunc(title, body, iconPath, target)
		return
	}
	omnitray.SendNotificationWithIcon(title, body, iconPath, target)
}

func (p *TwitchPlugin) ShutdownTimeout() time.Duration {
	return 30 * time.Second
}
