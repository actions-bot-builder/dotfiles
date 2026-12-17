package telegramfilter

import (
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
	cfg.TelegramFilter.Enabled = true
	cfg.TelegramFilter.Channels = []string{"samplechannel"}
	cfg.TelegramFilter.Queries = [][]string{{"Sample Game"}}
	return cfg
}

func TestPluginMenuItemsHiddenWhenConfigDisabled(t *testing.T) {
	cfg := testPluginConfig(t)
	cfg.TelegramFilter.Enabled = false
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
