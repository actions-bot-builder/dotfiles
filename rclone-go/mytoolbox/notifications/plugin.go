// OmniTray plugin for startup notifications.

package notifications

import (
	"context"
	"log/slog"
	"strings"
	"time"

	"github.com/actions-bot-builder/dotfiles/rclone-go/mytoolbox/config"
	pluginapi "github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-plugin-api"
)

type Plugin struct {
	pluginapi.BasePlugin
	cfg      *config.AppConfig
	notifier *Notifier
}

func NewPlugin(cfg *config.AppConfig) *Plugin {
	return &Plugin{
		cfg:      cfg,
		notifier: NewNotifier(cfg),
	}
}

func (p *Plugin) ID() string { return "global_notifications" }

func (p *Plugin) MenuItems() []pluginapi.MenuItem { return nil }

func (p *Plugin) IconContribution() pluginapi.IconContribution { return pluginapi.IconNormal }

func (p *Plugin) WidgetData() pluginapi.WidgetData { return nil }

func (p *Plugin) HandleAction(context.Context, string, string) {}

func (p *Plugin) ShutdownTimeout() time.Duration { return 15 * time.Second }

func (p *Plugin) Run(ctx context.Context, _ func()) {
	if p.cfg != nil && p.cfg.GlobalNotifications.Enabled && strings.TrimSpace(p.cfg.GlobalNotifications.Gist) != "" {
		if err := p.notifier.SyncAndNotify(ctx); err != nil && ctx.Err() == nil {
			slog.Warn("Global notifications: startup check failed", "error", err)
		}
	}
	<-ctx.Done()
}
