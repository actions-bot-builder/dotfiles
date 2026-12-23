// OmniTray plugin exposing system utilities and quick actions.

package utilities

import (
	"context"
	"fmt"
	"log/slog"
	"strings"
	"sync/atomic"
	"time"

	"github.com/actions-bot-builder/dotfiles/rclone-go/mytoolbox/config"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray"
	pluginapi "github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-plugin-api"
	"github.com/samber/lo"
)

// ServiceManager abstracts systemd user-service control (injectable for tests).
type ServiceManager interface {
	IsActive(ctx context.Context, service string) bool
	Start(ctx context.Context, service string) error
	Stop(ctx context.Context, service string) error
}

type UtilityAction string

const (
	actionQuick            = "quick"
	actionToggleKanata     = "toggle_kanata"
	actionRestartMyToolbox = "restart_mytoolbox"

	kanataService       = "kanata.service"
	mytoolboxService    = "mytoolbox"
	restartMyToolboxCmd = "systemctl --user restart " + mytoolboxService
	kanataPollEvery     = 15 * time.Second
)

type UtilitiesPlugin struct {
	pluginapi.BasePlugin
	cfg    *config.AppConfig
	svcMgr ServiceManager
	// kanataActive caches the last polled service state so MenuItems never
	// forks a subprocess per tray render.
	kanataActive   atomic.Bool
	quickActions   map[string]config.QuickAction
	actionHandlers map[UtilityAction]func(context.Context)
}

func NewUtilitiesPlugin(cfg *config.AppConfig) *UtilitiesPlugin {
	p := &UtilitiesPlugin{
		cfg:            cfg,
		svcMgr:         newServiceManager(),
		quickActions:   lo.SliceToMap(cfg.QuickActions, func(qa config.QuickAction) (string, config.QuickAction) { return qa.Command, qa }),
		actionHandlers: make(map[UtilityAction]func(context.Context), 2),
	}
	p.actionHandlers[actionToggleKanata] = func(ctx context.Context) {
		if p.kanataActive.Load() {
			if err := p.svcMgr.Stop(ctx, kanataService); err != nil {
				slog.Warn("Failed to stop kanata service", "error", err)
			}
		} else if err := p.svcMgr.Start(ctx, kanataService); err != nil {
			slog.Warn("Failed to start kanata service", "error", err)
		}
		p.refreshKanataActive(ctx)
	}
	p.actionHandlers[actionRestartMyToolbox] = func(ctx context.Context) {
		if err := omnitray.RunSystemCommand(ctx, restartMyToolboxCmd); err != nil {
			slog.Error("Failed to restart mytoolbox service", "error", err)
		}
	}
	return p
}

func (p *UtilitiesPlugin) ID() string { return "utilities" }

func (p *UtilitiesPlugin) MenuItems() []pluginapi.MenuItem {
	var items []pluginapi.MenuItem

	items = append(items, pluginapi.NewAction("📊  Open Memory Profiler", true, pluginapi.OpenURL("http://localhost:6060/debug/pprof/")))

	var kanataLabel string
	if p.kanataActive.Load() {
		kanataLabel = "⏹  Stop Kanata Service"
	} else {
		kanataLabel = "▶  Start Kanata Service"
	}
	items = append(items, pluginapi.NewAction(kanataLabel, true, pluginapi.PluginAction(actionToggleKanata)))
	items = append(items, pluginapi.NewAction("🔄  Restart MyToolbox", true, pluginapi.PluginAction(actionRestartMyToolbox)))

	for _, qa := range p.cfg.QuickActions {
		items = append(items, pluginapi.NewAction(
			fmt.Sprintf("⚡  %s", qa.Label),
			true,
			pluginapi.PluginAction(actionQuick, qa.Command),
			pluginapi.WithKey("qa_"+qa.Label),
		))
	}

	if len(items) == 0 {
		return nil
	}

	return []pluginapi.MenuItem{pluginapi.NewSubMenu("🔧  Utilities", items)}
}

func (p *UtilitiesPlugin) IconContribution() pluginapi.IconContribution {
	return pluginapi.IconNormal
}

func (p *UtilitiesPlugin) WidgetData() pluginapi.WidgetData {
	return nil
}

func (p *UtilitiesPlugin) HandleAction(ctx context.Context, action string, payload string) {
	act := UtilityAction(action)
	if handler, ok := p.actionHandlers[act]; ok {
		handler(ctx)
		return
	}
	if act == actionQuick {
		qa, ok := p.quickActions[payload]
		if !ok {
			return
		}
		executeQuickAction(ctx, qa)
	}
}

func (p *UtilitiesPlugin) Run(ctx context.Context, update func()) {
	p.SetUpdateFunc(update)
	defer p.ClearUpdateFunc()

	p.refreshKanataActive(ctx)
	omnitray.Every(ctx, kanataPollEvery, func() { p.refreshKanataActive(ctx) })
}

// refreshKanataActive polls the service manager once and notifies the tray when
// the cached state flips, so the kanata menu label stays current without
// MenuItems spawning systemctl.
func (p *UtilitiesPlugin) refreshKanataActive(ctx context.Context) {
	active := p.svcMgr.IsActive(ctx, kanataService)
	if p.kanataActive.CompareAndSwap(!active, active) {
		p.NotifyUpdate()
	}
}

func (p *UtilitiesPlugin) ShutdownTimeout() time.Duration {
	return 5 * time.Second
}

func executeQuickAction(ctx context.Context, qa config.QuickAction) {
	command := strings.TrimSpace(qa.Command)
	if err := config.ValidateQuickActionCommand(command); err != nil {
		slog.Warn("Quick action rejected", "name", qa.Label, "error", err)
		return
	}

	if qa.Background {
		if err := omnitray.RunSystemCommand(ctx, command); err != nil {
			slog.Error("Quick action failed", "name", qa.Label, "error", err)
		}
		return
	}

	script := quickActionTerminalScript(command)
	if err := omnitray.RunTerminal(script); err != nil {
		slog.Error("Quick action terminal failed", "name", qa.Label, "error", err)
	}
}
