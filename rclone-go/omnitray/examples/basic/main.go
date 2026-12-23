// Package main provides a basic example demonstrating OmniTray initialization and plugins.
package main

import (
	"context"
	"fmt"
	"log/slog"
	"os"
	"sync/atomic"
	"time"

	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray"
	pluginapi "github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-plugin-api"
)

type examplePlugin struct {
	pluginapi.BasePlugin
	startedAt time.Time
	clicks    atomic.Int64
}

func newExamplePlugin() *examplePlugin {
	return &examplePlugin{startedAt: time.Now()}
}

func (p *examplePlugin) ID() string {
	return "example"
}

func (p *examplePlugin) MenuItems() []pluginapi.MenuItem {
	uptime := time.Since(p.startedAt).Round(time.Second)
	clicks := p.clicks.Load()
	children := []pluginapi.MenuItem{
		pluginapi.NewLabel(
			fmt.Sprintf("Uptime: %s", uptime),
			pluginapi.WithKey("uptime"),
		),
		pluginapi.NewLabel(
			fmt.Sprintf("Clicks: %d", clicks),
			pluginapi.WithKey("clicks"),
		),
		pluginapi.Separator(),
		pluginapi.NewAction(
			"Increment counter",
			true,
			pluginapi.PluginAction("increment"),
			pluginapi.WithKey("increment"),
			pluginapi.WithIcon("list-add-symbolic"),
		),
		pluginapi.NewAction(
			"Run cancellable action",
			true,
			pluginapi.PluginAction("slow"),
			pluginapi.WithKey("slow"),
			pluginapi.WithIcon("system-run-symbolic"),
		),
		pluginapi.NewAction(
			"Open OmniTray repository",
			true,
			pluginapi.OpenURL("https://github.com/actions-bot-builder/dotfiles/tree/main/rclone-go/omnitray"),
			pluginapi.WithKey("repo"),
			pluginapi.WithIcon("help-browser-symbolic"),
		),
	}

	return []pluginapi.MenuItem{
		pluginapi.NewSubMenu(
			fmt.Sprintf("Example Plugin (%d)", clicks),
			children,
			pluginapi.WithKey("example-root"),
			pluginapi.WithIcon("applications-system-symbolic"),
		),
	}
}

func (p *examplePlugin) IconContribution() pluginapi.IconContribution {
	return pluginapi.IconNormal
}

func (p *examplePlugin) WidgetData() pluginapi.WidgetData {
	return pluginapi.WidgetData{
		"example_clicks":  p.clicks.Load(),
		"example_started": p.startedAt.Format(time.RFC3339),
	}
}

func (p *examplePlugin) HandleAction(ctx context.Context, action string, payload string) {
	_ = payload
	switch action {
	case "increment":
		p.clicks.Add(1)
		p.NotifyUpdate()
	case "slow":
		slog.Info("example action started")
		if !omnitray.SleepContext(ctx, 2*time.Second) {
			slog.Info("example action cancelled")
			return
		}
		p.clicks.Add(1)
		p.NotifyUpdate()
	}
}

func (p *examplePlugin) Run(ctx context.Context, update func()) {
	p.SetUpdateFunc(update)
	defer p.ClearUpdateFunc()

	omnitray.Every(ctx, 30*time.Second, p.NotifyUpdate)
}

func (p *examplePlugin) ShutdownTimeout() time.Duration {
	return 5 * time.Second
}

func main() {
	handler := slog.NewTextHandler(os.Stderr, &slog.HandlerOptions{Level: slog.LevelInfo})
	slog.SetDefault(slog.New(handler))

	omnitray.NewAppBuilder("OmniTray Example").
		WithPlugin(newExamplePlugin()).
		Run()
}
