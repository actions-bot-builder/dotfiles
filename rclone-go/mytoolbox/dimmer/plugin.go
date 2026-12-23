// OmniTray plugin controlling the wl-dimmer screen dimmer.

package dimmer

import (
	"context"
	"fmt"
	"math"
	"net"
	"os"
	"os/exec"
	"path/filepath"
	"strconv"
	"strings"
	"sync"
	"time"

	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray"
	pluginapi "github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-plugin-api"
)

type DimmerPlugin struct {
	pluginapi.BasePlugin
	mu         sync.RWMutex
	state      dimmerPluginState
	socketPath string
}

type dimmerPluginState struct {
	running bool
	alpha   float64
}

type DimmerAction string

const (
	actionToggle     = "toggle"
	actionSet        = "set"
	dimmerSocketName = "wl-dimmer.sock"
	dimmerBinaryName = "wl-dim"
	dimmerAlphaKey   = "Alpha"
)

func NewDimmerPlugin() *DimmerPlugin {
	plugin := &DimmerPlugin{
		state: dimmerPluginState{
			running: false,
			alpha:   0.5,
		},
	}
	if runtimeDir := os.Getenv("XDG_RUNTIME_DIR"); runtimeDir != "" {
		plugin.socketPath = filepath.Join(runtimeDir, dimmerSocketName)
	}
	return plugin
}

func (p *DimmerPlugin) ID() string { return "dimmer" }

func (p *DimmerPlugin) MenuItems() []pluginapi.MenuItem {
	p.mu.RLock()
	running := p.state.running
	currentAlpha := p.state.alpha
	p.mu.RUnlock()

	statusIcon := "○"
	statusText := "OFF"
	if running {
		statusIcon = "●"
		statusText = fmt.Sprintf("ON (%.2f)", currentAlpha)
	}

	title := fmt.Sprintf("%s  Dimmer: %s", statusIcon, statusText)

	var sub []pluginapi.MenuItem
	toggleLabel := "▶  Turn ON"
	if running {
		toggleLabel = "⏹  Turn OFF"
	}
	sub = append(sub, pluginapi.NewAction(toggleLabel, true, pluginapi.PluginAction(actionToggle)))
	sub = append(sub, pluginapi.Separator())

	for v := 0.2; v <= 0.85; v += 0.1 {
		labelVal := fmt.Sprintf("%.1f", v)
		isSelected := running && math.Abs(currentAlpha-v) < 0.05
		prefix := "   "
		if isSelected {
			prefix = "✓  "
		}

		sub = append(sub, pluginapi.NewAction(
			fmt.Sprintf("%s%s", prefix, labelVal),
			true,
			pluginapi.PluginAction(actionSet, labelVal),
		))
	}

	return []pluginapi.MenuItem{pluginapi.NewSubMenu(title, sub).WithKey("dimmer_root")}
}

func (p *DimmerPlugin) IconContribution() pluginapi.IconContribution {
	return pluginapi.IconNormal
}

func (p *DimmerPlugin) WidgetData() pluginapi.WidgetData {
	return nil
}

func (p *DimmerPlugin) HandleAction(ctx context.Context, action string, payload string) {
	switch DimmerAction(action) {
	case actionToggle:
		p.mu.RLock()
		running := p.state.running
		p.mu.RUnlock()

		if running {
			_ = exec.CommandContext(ctx, dimmerBinaryName, "stop").Run()
		} else {
			_ = exec.CommandContext(ctx, dimmerBinaryName).Run()
		}
	case actionSet:
		_ = exec.CommandContext(ctx, dimmerBinaryName, "-a", payload).Run()
	}

	if p.updateState(ctx) {
		p.NotifyUpdate()
	}
}

func (p *DimmerPlugin) Run(ctx context.Context, update func()) {
	p.SetUpdateFunc(update)
	defer p.ClearUpdateFunc()

	p.updateState(ctx)
	p.NotifyUpdate()

	omnitray.Every(ctx, 3*time.Second, func() {
		if p.updateState(ctx) {
			p.NotifyUpdate()
		}
	})
}

func (p *DimmerPlugin) ShutdownTimeout() time.Duration {
	return 5 * time.Second
}

func (p *DimmerPlugin) queryState(ctx context.Context) (bool, float64) {
	running := false
	if p.socketPath != "" {
		if _, err := os.Stat(p.socketPath); err == nil {
			dialer := net.Dialer{Timeout: 100 * time.Millisecond}
			conn, err := dialer.DialContext(ctx, "unix", p.socketPath)
			if err == nil {
				running = true
				_ = conn.Close()
			}
		}
	}

	// Fork wl-dim only while the dimmer is actually running: without the
	// socket, "wl-dim status" fails anyway and alpha stays at the default, so
	// forking it every tick just churns processes while dimming is off.
	alpha := 0.5
	if running {
		out, err := exec.CommandContext(ctx, dimmerBinaryName, "status").Output()
		if err == nil {
			for line := range strings.SplitSeq(string(out), "\n") {
				key, val, ok := strings.Cut(strings.TrimSpace(line), ":")
				if !ok || key != dimmerAlphaKey {
					continue
				}
				if parsed, err := strconv.ParseFloat(strings.TrimSpace(val), 64); err == nil {
					alpha = parsed
				}
			}
		}
	}
	return running, alpha
}

func (p *DimmerPlugin) updateState(ctx context.Context) bool {
	running, alpha := p.queryState(ctx)
	p.mu.Lock()
	changed := p.state.running != running || p.state.alpha != alpha
	p.state.running = running
	p.state.alpha = alpha
	p.mu.Unlock()
	return changed
}
