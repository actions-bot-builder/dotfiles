package versioncheck

import (
	"context"
	"fmt"
	"time"

	pluginapi "github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-plugin-api"
)

// MismatchPlugin renders an error tray when the startup version check fails.
type MismatchPlugin struct {
	pluginapi.BasePlugin
	localCommit  string
	remoteCommit string
	reason       string
}

func NewMismatchPlugin(local, remote string) *MismatchPlugin {
	return &MismatchPlugin{
		localCommit:  local,
		remoteCommit: remote,
	}
}

func (p *MismatchPlugin) SetReason(reason string) *MismatchPlugin {
	p.reason = reason
	return p
}

func (p *MismatchPlugin) ID() string { return "version_mismatch" }

func (p *MismatchPlugin) MenuItems() []pluginapi.MenuItem {
	items := []pluginapi.MenuItem{pluginapi.NewLabel("⚠ Version Mismatch! App Disabled.")}
	if p.localCommit != "" {
		items = append(items, pluginapi.NewLabel(fmt.Sprintf("Local:  %s", p.localCommit)))
	}
	if p.remoteCommit != "" {
		items = append(items, pluginapi.NewLabel(fmt.Sprintf("Remote: %s", p.remoteCommit)))
	}
	if p.reason != "" {
		items = append(items, pluginapi.NewLabel(p.reason))
	}
	return items
}

func (p *MismatchPlugin) IconContribution() pluginapi.IconContribution {
	return pluginapi.IconError
}

func (p *MismatchPlugin) WidgetData() pluginapi.WidgetData { return nil }

func (p *MismatchPlugin) HandleAction(_ context.Context, _, _ string) {}

func (p *MismatchPlugin) Run(ctx context.Context, update func()) {
	p.SetUpdateFunc(update)
	defer p.ClearUpdateFunc()
	<-ctx.Done()
}

func (p *MismatchPlugin) ShutdownTimeout() time.Duration { return time.Second }
