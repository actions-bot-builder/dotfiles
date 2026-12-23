package utilities

import (
	"context"
	"testing"

	"github.com/actions-bot-builder/dotfiles/rclone-go/mytoolbox/config"
	pluginapi "github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-plugin-api"
	"github.com/stretchr/testify/require"
)

type mockServiceManager struct {
	active        bool
	starts        int
	stops         int
	isActiveCalls int
}

func (m *mockServiceManager) IsActive(_ context.Context, _ string) bool {
	m.isActiveCalls++
	return m.active
}

func (m *mockServiceManager) Start(_ context.Context, _ string) error {
	m.starts++
	m.active = true
	return nil
}

func (m *mockServiceManager) Stop(_ context.Context, _ string) error {
	m.stops++
	m.active = false
	return nil
}

func findItemByAction(items []pluginapi.MenuItem, action string) *pluginapi.MenuItem {
	for _, it := range items {
		if it.Type == pluginapi.MenuItemAction && it.Action.Type == pluginapi.ActionPlugin && it.Action.Action == action {
			return &it
		}
		if it.Type == pluginapi.MenuItemSubMenu {
			var children []pluginapi.MenuItem
			for _, c := range it.Children {
				if c != nil {
					children = append(children, *c)
				}
			}
			if found := findItemByAction(children, action); found != nil {
				return found
			}
		}
	}
	return nil
}

func TestUtilitiesMenuItemsContainsRestartMyToolbox(t *testing.T) {
	cfg := &config.AppConfig{}
	p := NewUtilitiesPlugin(cfg)

	items := p.MenuItems()
	require.NotEmpty(t, items)

	restartItem := findItemByAction(items, actionRestartMyToolbox)
	require.NotNil(t, restartItem, "expected a restart_mytoolbox action in the utilities menu")
}

// TestUtilitiesKanataToggle drives the production toggle handler from
// plugin.go through the real HandleAction dispatch, with only the service
// manager swapped for a mock.
func TestUtilitiesKanataToggle(t *testing.T) {
	cfg := &config.AppConfig{}
	p := NewUtilitiesPlugin(cfg)
	mockMgr := &mockServiceManager{active: false}
	p.svcMgr = mockMgr

	p.HandleAction(context.Background(), actionToggleKanata, "")
	require.True(t, mockMgr.active, "toggle must start the service when it is inactive")
	require.Equal(t, 1, mockMgr.starts)

	p.HandleAction(context.Background(), actionToggleKanata, "")
	require.False(t, mockMgr.active, "toggle must stop the service when it is active")
	require.Equal(t, 1, mockMgr.stops)
}

func TestMenuItemsNeverPollsServiceManager(t *testing.T) {
	cfg := &config.AppConfig{}
	p := NewUtilitiesPlugin(cfg)
	mockMgr := &mockServiceManager{active: true}
	p.svcMgr = mockMgr

	for range 50 {
		_ = p.MenuItems()
	}

	require.Zero(t, mockMgr.isActiveCalls, "MenuItems must read cached atomic state, not fork systemctl per render")
	require.Zero(t, mockMgr.starts)
	require.Zero(t, mockMgr.stops)
}

func TestRefreshKanataActiveEmitsUpdateOnlyOnStateTransition(t *testing.T) {
	cfg := &config.AppConfig{}
	p := NewUtilitiesPlugin(cfg)
	mockMgr := &mockServiceManager{active: false}
	p.svcMgr = mockMgr

	updates := 0
	p.SetUpdateFunc(func() { updates++ })

	p.refreshKanataActive(context.Background())
	require.Equal(t, 0, updates, "initial poll matching the zero-value cache must not refresh the tray")

	mockMgr.active = true
	p.refreshKanataActive(context.Background())
	require.Equal(t, 1, updates, "transition to active must signal a tray update")

	p.refreshKanataActive(context.Background())
	require.Equal(t, 1, updates, "unchanged state must not signal another update")

	mockMgr.active = false
	p.refreshKanataActive(context.Background())
	require.Equal(t, 2, updates, "transition to inactive must signal a tray update")
}
