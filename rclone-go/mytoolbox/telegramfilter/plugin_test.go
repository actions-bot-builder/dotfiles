package telegramfilter

import (
	"context"
	"os"
	"path/filepath"
	"strings"
	"testing"
	"time"

	"github.com/actions-bot-builder/dotfiles/rclone-go/mytoolbox/config"
	pluginapi "github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-plugin-api"
)

func testPluginConfig(t *testing.T) config.AppConfig {
	t.Helper()
	t.Setenv("HOME", t.TempDir())
	t.Setenv("XDG_CACHE_HOME", filepath.Join(t.TempDir(), "cache"))
	t.Setenv("XDG_CONFIG_HOME", filepath.Join(t.TempDir(), "config"))

	cfg := config.DefaultConfig()
	cfg.Telegram.Filter.Enabled = true
	cfg.Telegram.Filter.Channels = []string{"samplechannel"}
	cfg.Telegram.Filter.Queries = [][]string{{"Sample Game"}}
	return cfg
}

func TestPluginMenuItemsHiddenWhenConfigDisabled(t *testing.T) {
	cfg := testPluginConfig(t)
	cfg.Telegram.Filter.Enabled = false
	plugin := NewPlugin(&cfg)
	if items := plugin.MenuItems(); items != nil {
		t.Fatalf("expected no menu items, got %+v", items)
	}
}

func TestPluginShowsRecentMatchesAndStandbyState(t *testing.T) {
	cfg := testPluginConfig(t)
	plugin := NewPlugin(&cfg)

	plugin.state.sender = true
	plugin.state.status = statusOK
	check := time.Date(2024, 1, 2, 12, 0, 0, 0, time.Local)
	plugin.state.lastCheck = &check
	plugin.state.matches = []Post{{
		Channel: "samplechannel",
		URL:     "https://t.me/samplechannel/102",
		Text:    "Sample Game available",
	}}

	items := plugin.MenuItems()
	if len(items) != 1 || items[0].Type != pluginapi.MenuItemSubMenu {
		t.Fatalf("unexpected menu: %+v", items)
	}
	if !strings.Contains(items[0].Label, "OK") {
		t.Fatalf("title = %q", items[0].Label)
	}
	if len(items[0].Children) == 0 {
		t.Fatal("expected submenu entries")
	}
	found := false
	for _, child := range items[0].Children {
		if child.Action.Type == pluginapi.ActionOpenURL && child.Action.Value == "https://t.me/samplechannel/102" {
			found = true
		}
	}
	if !found {
		t.Fatal("expected a recent-match entry opening the original post")
	}

	plugin.state.sender = false
	plugin.monitor.election = fixedElection{master: false, node: "host-b"}
	items = plugin.MenuItems()
	if !strings.Contains(items[0].Label, "Standby") || !strings.Contains(items[0].Label, "host-b") {
		t.Fatalf("standby title = %q", items[0].Label)
	}
}

func TestPluginHotReloadsMenuVisibilityOnConfigChange(t *testing.T) {
	t.Setenv("HOME", t.TempDir())
	t.Setenv("XDG_CACHE_HOME", filepath.Join(t.TempDir(), "cache"))
	t.Setenv("XDG_CONFIG_HOME", filepath.Join(t.TempDir(), "config"))
	t.Setenv("DOTFILES_SYNC_REPO", "")

	configPath := filepath.Join(t.TempDir(), "config.yaml")
	disabledYAML := strings.Join([]string{
		"version: 1",
		"telegram:",
		"  bot_token: token",
		"  chat_id: '123'",
		"  filter:",
		"    enabled: false",
		"    polling_interval: 5m",
		"    channels: [samplechannel]",
		"    queries: [['Sample Game']]",
	}, "\n") + "\n"
	writeConfigAtomic(t, configPath, disabledYAML)

	cfg, err := config.Load(configPath)
	if err != nil {
		t.Fatalf("config.Load() error = %v", err)
	}

	plugin := NewPlugin(cfg)
	plugin.monitor.election = fixedElection{master: false, node: "host-b"}
	plugin.monitor.marker = filepath.Join(t.TempDir(), "missing-marker")
	plugin.monitor.configReloadDebounce = 20 * time.Millisecond
	_ = os.Remove(plugin.monitor.marker)

	if items := plugin.MenuItems(); items != nil {
		t.Fatalf("expected no menu items initially, got %+v", items)
	}

	updates := make(chan struct{}, 16)
	ctx, cancel := context.WithCancel(context.Background())
	done := make(chan struct{})
	go func() {
		defer close(done)
		plugin.Run(ctx, func() {
			select {
			case updates <- struct{}{}:
			default:
			}
		})
	}()
	defer func() {
		cancel()
		<-done
	}()

	enabledYAML := strings.Replace(disabledYAML, "enabled: false", "enabled: true", 1)
	writeConfigAtomic(t, configPath, enabledYAML)

	deadline := time.Now().Add(3 * time.Second)
	for len(plugin.MenuItems()) == 0 {
		if time.Now().After(deadline) {
			t.Fatal("menu items did not appear after enabling telegram.filter in config.yaml")
		}
		select {
		case <-updates:
		case <-time.After(15 * time.Millisecond):
		}
	}

	writeConfigAtomic(t, configPath, disabledYAML)

	deadline = time.Now().Add(3 * time.Second)
	for plugin.MenuItems() != nil {
		if time.Now().After(deadline) {
			t.Fatal("menu items did not disappear after disabling telegram.filter in config.yaml")
		}
		select {
		case <-updates:
		case <-time.After(15 * time.Millisecond):
		}
	}
}
