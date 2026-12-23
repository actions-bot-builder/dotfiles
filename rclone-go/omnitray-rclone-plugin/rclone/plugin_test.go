package rclone

import (
	"context"
	"encoding/json"
	"os"
	"path/filepath"
	"strings"
	"testing"
	"time"

	pluginapi "github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-plugin-api"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/config"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/internal/testenv"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/internal/testutil"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/links"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/types"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/watcher"
	"github.com/stretchr/testify/require"
)

func newTestPlugin(remotes []config.RcloneRemoteConfig) *RclonePlugin {
	cfg := &config.AppConfig{
		StatusDir: os.TempDir(),
		RcloneWatcher: config.RcloneWatcherConfig{
			Enabled: true,
			Remotes: remotes,
		},
		Icons: config.DefaultIconConfig(),
	}
	p := NewRclonePlugin(cfg)
	// Prevent tests from launching real terminal windows or copying to clipboard.
	p.terminal = TerminalRunnerFunc(func(string) error { return nil })
	p.clipboard = func(context.Context, string) error { return nil }
	return p
}

// newConfiguredPlugin returns a plugin whose single remote already has an
// rclone config on disk, so operational menu entries are rendered.
func newConfiguredPlugin(t *testing.T) (*RclonePlugin, string) {
	t.Helper()
	tmp := t.TempDir()
	t.Setenv("XDG_CONFIG_HOME", tmp)
	localPath := filepath.Join(tmp, "sync")
	testutil.MustMkdirAll(t, localPath)
	configPath := config.GetRcloneConfigPath(localPath)
	testutil.MustMkdirAll(t, filepath.Dir(configPath))
	testutil.MustWriteFile(t, configPath, []byte("[example-remote]\ntype = mega\n"))
	return newTestPlugin([]config.RcloneRemoteConfig{
		{LocalPath: localPath, RemotePath: "example-remote:sync"},
	}), localPath
}

func channelClosed(ch <-chan struct{}) bool {
	select {
	case <-ch:
		return true
	default:
		return false
	}
}

func derefMenuItems(items []*pluginapi.MenuItem) []pluginapi.MenuItem {
	if len(items) == 0 {
		return nil
	}
	result := make([]pluginapi.MenuItem, 0, len(items))
	for _, item := range items {
		if item != nil {
			result = append(result, *item)
		}
	}
	return result
}

// findItemRecursive searches items and their children for an item matching pred.
func findItemRecursive(items []pluginapi.MenuItem, pred func(pluginapi.MenuItem) bool) (pluginapi.MenuItem, bool) {
	for _, item := range items {
		if pred(item) {
			return item, true
		}
		if item.Type == pluginapi.MenuItemSubMenu {
			if found, ok := findItemRecursive(derefMenuItems(item.Children), pred); ok {
				return found, ok
			}
		}
	}
	return pluginapi.MenuItem{}, false
}

func findAction(items []pluginapi.MenuItem, action string) (pluginapi.MenuItem, bool) {
	return findItemRecursive(items, func(it pluginapi.MenuItem) bool {
		return it.Type == pluginapi.MenuItemAction && it.Action.Action == action
	})
}

func TestMenuWithoutConfigOnlyOffersConnectAndGlobalActions(t *testing.T) {
	tmp := t.TempDir()
	t.Setenv("XDG_CONFIG_HOME", tmp)
	localPath := filepath.Join(tmp, "testsync")
	testutil.MustMkdirAll(t, localPath)

	p := newTestPlugin([]config.RcloneRemoteConfig{
		{LocalPath: localPath, RemotePath: "example-remote:sync"},
	})
	items := p.MenuItems()
	require.NotEmpty(t, items)

	item, ok := findItemRecursive(items, func(it pluginapi.MenuItem) bool {
		return it.Type == pluginapi.MenuItemAction &&
			strings.Contains(it.Label, "Connect") &&
			it.Action.Type == pluginapi.ActionPlugin &&
			it.Action.Action == ActionConnectAccount && it.Action.Payload == localPath
	})
	require.True(t, ok, "expected connect_account action for the unconfigured remote")
	require.Equal(t, ActionConnectAccount, item.Action.Action)

	var pluginActions []string
	var walk func([]pluginapi.MenuItem)
	walk = func(mis []pluginapi.MenuItem) {
		for _, it := range mis {
			if it.Type == pluginapi.MenuItemAction && it.Action.Type == pluginapi.ActionPlugin {
				pluginActions = append(pluginActions, it.Action.Action)
			}
			if it.Type == pluginapi.MenuItemSubMenu {
				walk(derefMenuItems(it.Children))
			}
		}
	}
	walk(items)
	for _, action := range pluginActions {
		require.Contains(t, []string{ActionConnectAccount, ActionTriggerAll, ActionOpenConfigBackups}, action,
			"an unconfigured remote must not expose operational actions")
	}
}

func TestMenuWithConfigShowsGlobalAndRemoteSubmenus(t *testing.T) {
	p, _ := newConfiguredPlugin(t)
	items := p.MenuItems()
	require.GreaterOrEqual(t, len(items), 3, "expected global submenu, separator and remote submenu")

	require.Equal(t, pluginapi.MenuItemSubMenu, items[0].Type)
	require.Contains(t, items[0].Label, "Rclone Watcher")

	_, hasTrigger := findItemRecursive(items, func(it pluginapi.MenuItem) bool {
		return it.Type == pluginapi.MenuItemAction && strings.Contains(it.Label, "Trigger sync")
	})
	require.True(t, hasTrigger, "expected Trigger sync action inside the remote submenu")
}

func TestMenuFromWatcherStatus(t *testing.T) {
	for _, tc := range []struct {
		name         string
		mutate       func(*watcher.RemoteStatus)
		wantLabel    string
		wantAction   string
		absentLabel  string
		absentAction string
	}{
		{
			name:      "hash warning shows advisory",
			mutate:    func(rs *watcher.RemoteStatus) { rs.HasHashWarning = true },
			wantLabel: "Hash blank warnings",
		},
		{
			name:       "marker error offers generate",
			mutate:     func(rs *watcher.RemoteStatus) { rs.IsMarkerError = true },
			wantAction: ActionGenerateMarker,
		},
		{
			name:         "no marker error hides generate",
			mutate:       func(*watcher.RemoteStatus) {},
			absentLabel:  "Generate marker",
			absentAction: ActionGenerateMarker,
		},
		{
			name: "max delete offers approval instead of resync",
			mutate: func(rs *watcher.RemoteStatus) {
				rs.MaxDeleteReached = true
				rs.IsCriticalError = true
			},
			wantAction:   ActionApproveDeletes,
			absentAction: ActionResync,
		},
	} {
		t.Run(tc.name, func(t *testing.T) {
			p, localPath := newConfiguredPlugin(t)
			status := watcher.RemoteStatus{
				PathName:    config.GetDisplayName(localPath),
				DisplayText: config.GetDisplayName(localPath) + ": Idle",
				IconName:    p.cfg.Icons.IdleMenu,
			}
			tc.mutate(&status)
			p.watcher.SetMenuStatus(localPath, status)

			items := p.MenuItems()
			if tc.wantLabel != "" {
				_, found := findItemRecursive(items, func(it pluginapi.MenuItem) bool {
					return it.Type == pluginapi.MenuItemLabel && strings.Contains(it.Label, tc.wantLabel)
				})
				require.True(t, found, "expected label containing %q", tc.wantLabel)
			}
			if tc.absentLabel != "" {
				_, found := findItemRecursive(items, func(it pluginapi.MenuItem) bool {
					return strings.Contains(it.Label, tc.absentLabel)
				})
				require.False(t, found, "did not expect label containing %q", tc.absentLabel)
			}
			if tc.wantAction != "" {
				item, found := findAction(items, tc.wantAction)
				require.True(t, found, "expected %q action", tc.wantAction)
				require.Equal(t, pluginapi.ActionPlugin, item.Action.Type)
				require.Equal(t, localPath, item.Action.Payload)
			}
			if tc.absentAction != "" {
				_, found := findAction(items, tc.absentAction)
				require.False(t, found, "did not expect %q action", tc.absentAction)
			}
		})
	}
}

func TestApproveDeletesQueuesBypassCommand(t *testing.T) {
	p, localPath := newConfiguredPlugin(t)
	p.watcher.SetMenuStatus(localPath, watcher.RemoteStatus{
		PathName: "sync", DisplayText: "sync: DELETE LIMIT REACHED", MaxDeleteReached: true, IsCriticalError: true,
	})

	go p.HandleAction(context.Background(), ActionApproveDeletes, localPath)
	cmd := testutil.ReceiveEventually(t, p.triggerCh, time.Second)
	require.True(t, cmd.BypassMaxDelete)
	require.False(t, cmd.Resync)
}

func TestIconContributionFromConsecutiveErrors(t *testing.T) {
	for _, tc := range []struct {
		name      string
		threshold uint32
		errors    uint32
		want      pluginapi.IconContribution
	}{
		{name: "no errors", threshold: 5, errors: 0, want: pluginapi.IconNormal},
		{name: "single failure stays normal", threshold: 5, errors: 1, want: pluginapi.IconNormal},
		{name: "two failures warn", threshold: 5, errors: 2, want: pluginapi.IconWarning},
		{name: "below threshold warns", threshold: 5, errors: 4, want: pluginapi.IconWarning},
		{name: "at threshold errors", threshold: 5, errors: 5, want: pluginapi.IconError},
		{name: "below threshold with low limit warns", threshold: 3, errors: 2, want: pluginapi.IconWarning},
		{name: "at low threshold errors", threshold: 3, errors: 3, want: pluginapi.IconError},
		{name: "reset recovers", threshold: 3, errors: 0, want: pluginapi.IconNormal},
	} {
		t.Run(tc.name, func(t *testing.T) {
			localPath := filepath.Join(t.TempDir(), "sync")
			p := newTestPlugin([]config.RcloneRemoteConfig{
				{LocalPath: localPath, RemotePath: "remote:sync"},
			})
			p.cfg.RcloneWatcher.LockErrorThreshold = tc.threshold
			p.watcher.TestSetConsecutiveErrors(localPath, tc.errors)
			require.Equal(t, tc.want, p.IconContribution())
		})
	}
}

// A bisync in flight is transient; driving the app icon from it made the tray
// icon toggle on every sync (and Plasma re-reads the SNI item on NewIcon, which
// dropped it from the panel). Only a user-paused remote may use the pause icon.
func TestIconContributionUsesPauseOnlyForPausedRemotes(t *testing.T) {
	for _, tc := range []struct {
		name   string
		status watcher.RemoteStatus
		want   pluginapi.IconContribution
	}{
		{
			name:   "syncing stays on the normal icon",
			status: watcher.RemoteStatus{PathName: "sync", DisplayText: "sync: Syncing (2s)", IsSyncing: true},
			want:   pluginapi.IconNormal,
		},
		{
			name:   "paused remote shows the pause icon",
			status: watcher.RemoteStatus{PathName: "sync", DisplayText: "sync: Paused", IsPaused: true},
			want:   pluginapi.IconPaused,
		},
		{
			name:   "idle remote stays normal",
			status: watcher.RemoteStatus{PathName: "sync", DisplayText: "sync: OK"},
			want:   pluginapi.IconNormal,
		},
	} {
		t.Run(tc.name, func(t *testing.T) {
			localPath := filepath.Join(t.TempDir(), "sync")
			p := newTestPlugin([]config.RcloneRemoteConfig{
				{LocalPath: localPath, RemotePath: "remote:sync"},
			})
			p.watcher.SetMenuStatus(localPath, tc.status)
			require.Equal(t, tc.want, p.IconContribution())
		})
	}
}

func TestIconContributionFromStatusDirectory(t *testing.T) {
	now := time.Now().UTC()
	for _, tc := range []struct {
		name    string
		state   watcher.RemoteDiskState
		overdue bool
		want    pluginapi.IconContribution
		// clearsOnSuccess also verifies the stale error count is dropped after a
		// successful sync so the next startup does not restore it.
		clearsOnSuccess bool
	}{
		{
			name:            "error file reports error until a successful sync",
			state:           watcher.RemoteDiskState{LastError: &now, ErrorCount: 3},
			want:            pluginapi.IconError,
			clearsOnSuccess: true,
		},
		{
			name:  "stale error count without error file is ignored",
			state: watcher.RemoteDiskState{ErrorCount: 10, LastSuccess: &now},
			want:  pluginapi.IconNormal,
		},
		{
			name:    "overdue successful sync stays normal",
			state:   watcher.RemoteDiskState{LastSuccess: &now},
			overdue: true,
			want:    pluginapi.IconNormal,
		},
	} {
		t.Run(tc.name, func(t *testing.T) {
			tmp := t.TempDir()
			t.Setenv("XDG_CONFIG_HOME", tmp)
			localPath := filepath.Join(tmp, "sync")
			testutil.MustMkdirAll(t, localPath)
			configPath := config.GetRcloneConfigPath(localPath)
			testutil.MustMkdirAll(t, filepath.Dir(configPath))
			testutil.MustWriteFile(t, configPath, []byte("[remote]\ntype = mega\n"))

			statusDir := filepath.Join(tmp, "status")
			testutil.MustMkdirAll(t, statusDir)
			pathID := config.GetPathID(localPath)

			data, _ := json.Marshal(tc.state)
			testutil.MustWriteFile(t, filepath.Join(statusDir, pathID+".json"), data)

			p := newTestPlugin([]config.RcloneRemoteConfig{
				{LocalPath: localPath, RemotePath: "remote:sync"},
			})
			p.watcher.Cfg.StatusDir = statusDir
			p.watcher.TestSetStatusDir(statusDir)
			if tc.overdue {
				p.watcher.Cfg.RcloneWatcher.PeriodicSyncInterval = 60 * time.Second
				p.watcher.TestSetOverdueStatus(localPath, time.Now().Add(-time.Hour))
			}
			p.watcher.TestReloadFromStatusDir(localPath, statusDir)

			require.Equal(t, tc.want, p.IconContribution())
			if !tc.clearsOnSuccess {
				return
			}
			p.watcher.TestSimulateSyncSuccess(localPath)
			require.Equal(t, pluginapi.IconNormal, p.IconContribution())
			st := p.watcher.ReadDiskState(pathID)
			require.Zero(t, st.ErrorCount, "handleSyncSuccess must clear the error_count")
		})
	}
}

func TestShutdownTimeoutOutlivesWatcherWindow(t *testing.T) {
	require.Equal(t, watcher.GracefulShutdownTimeout+5*time.Second, newTestPlugin(nil).ShutdownTimeout())
}

type blockingCommander struct {
	started chan struct{}
	release chan struct{}
}

func argsContain(args []string, subcommand string) bool {
	for _, a := range args {
		if a == subcommand {
			return true
		}
	}
	return false
}

func (c *blockingCommander) RunRclone(ctx context.Context, _ string, args []string, _ watcher.ExecutionOptions) (string, int, error) {
	if argsContain(args, "lsjson") {
		return `{"IsDir":false,"Path":"marker","Size":1}`, 0, nil
	}
	if !argsContain(args, "bisync") {
		return "", 0, nil
	}
	select {
	case c.started <- struct{}{}:
	default:
	}
	select {
	case <-ctx.Done():
		return "", -1, ctx.Err()
	case <-c.release:
		return "", 0, nil
	}
}

// Run must block until the watcher finishes draining active bisyncs; returning
// early let systemd SIGKILL in-flight rclone and leave lock files behind.
func TestRunWaitsForWatcherOnShutdown(t *testing.T) {
	tmp := t.TempDir()
	t.Setenv("XDG_CONFIG_HOME", tmp)
	localPath := filepath.Join(tmp, "sync")
	testutil.MustMkdirAll(t, localPath)

	configPath := config.GetRcloneConfigPath(localPath)
	testutil.MustMkdirAll(t, filepath.Dir(configPath))
	testutil.MustWriteFile(t, configPath, []byte("[test]\ntype = s3\n"))

	markerName := config.MarkerFileName(localPath)
	testutil.MustWriteFile(t, filepath.Join(localPath, markerName), []byte("ok"))

	watcherCfg := config.DefaultRcloneWatcherConfig()
	watcherCfg.Enabled = true
	watcherCfg.Remotes = []config.RcloneRemoteConfig{
		{LocalPath: localPath, RemotePath: "test:sync"},
	}
	cfg := &config.AppConfig{
		StatusDir:     filepath.Join(tmp, "status"),
		RcloneWatcher: watcherCfg,
		Icons:         config.DefaultIconConfig(),
	}
	p := NewRclonePlugin(cfg)
	p.terminal = TerminalRunnerFunc(func(string) error { return nil })
	p.clipboard = func(context.Context, string) error { return nil }
	p.watcher.SetMarkerFile(localPath, markerName)

	blocker := &blockingCommander{
		started: make(chan struct{}, 1),
		release: make(chan struct{}),
	}
	p.watcher.SetCommander(blocker)

	ctx, cancel := context.WithCancel(context.Background())
	runDone := make(chan struct{})
	go func() {
		p.Run(ctx, func() {})
		close(runDone)
	}()

	p.triggerCh <- watcher.QueuedCommand{CmdType: watcher.CmdBisync, LocalPath: localPath, Force: true}
	_ = testutil.ReceiveEventually(t, blocker.started, 5*time.Second)

	cancel()
	require.Never(t, func() bool { return channelClosed(runDone) }, 2*time.Second, 25*time.Millisecond,
		"Run returned before bisync finished")

	close(blocker.release)
	require.Eventually(t, func() bool { return channelClosed(runDone) }, 5*time.Second, 25*time.Millisecond,
		"Run did not return after bisync finished")
}

// Once the rclone config appears on disk the handler must create the local
// directory and enqueue an initial --resync command.
func TestConnectAccountCreatesLocalDirAndQueuesInitialResync(t *testing.T) {
	tmp := t.TempDir()
	t.Setenv("XDG_CONFIG_HOME", tmp)

	localPath := filepath.Join(tmp, "NewSync")
	cfg := &config.AppConfig{
		StatusDir: filepath.Join(tmp, "status"),
		RcloneWatcher: config.RcloneWatcherConfig{
			Remotes: []config.RcloneRemoteConfig{
				{LocalPath: localPath, RemotePath: "newremote:sync/"},
			},
		},
		Icons: config.DefaultIconConfig(),
	}
	p := NewRclonePlugin(cfg)
	p.terminal = TerminalRunnerFunc(func(string) error { return nil })
	var copiedCmd string
	p.clipboard = func(_ context.Context, cmd string) error {
		copiedCmd = cmd
		return nil
	}

	_, err := os.Stat(localPath)
	require.True(t, os.IsNotExist(err), "local dir must not exist before the action")

	configPath := config.GetRcloneConfigPath(localPath)
	testutil.MustMkdirAll(t, filepath.Dir(configPath))
	testutil.MustWriteFile(t, configPath, []byte("[newremote]\ntype = s3\n"))

	// The remote marker is created with `rclone touch`. Use a slow fake so the
	// test can prove the resync is not queued until that command completes.
	binDir := testenv.ExecutableTempDir(t)
	touchDone := filepath.Join(tmp, "touch-done")
	script := "#!/bin/sh\nsleep 1\nprintf done > \"$TOUCH_DONE\"\nexit 0\n"
	testutil.MustWriteFile(t, filepath.Join(binDir, "rclone"), []byte(script))
	require.NoError(t, os.Chmod(filepath.Join(binDir, "rclone"), 0755))
	t.Setenv("PATH", binDir+string(os.PathListSeparator)+os.Getenv("PATH"))
	t.Setenv("TOUCH_DONE", touchDone)

	p.HandleAction(context.Background(), ActionConnectAccount, localPath)

	cmd := testutil.ReceiveEventually(t, p.triggerCh, 12*time.Second)
	require.True(t, cmd.Resync, "an initial --resync command must be queued after config appears")
	require.True(t, cmd.Force)
	require.Equal(t, localPath, cmd.LocalPath)
	require.Contains(t, copiedCmd, "config", "the connect command must be copied to clipboard without invoking the system clipboard")
	require.FileExists(t, touchDone,
		"the resync must not be queued before the remote marker is created; otherwise the first sync fails with MARKER_ERROR")

	_, err = os.Stat(localPath)
	require.NoError(t, err, "local dir must be created after connect_account completes")
	marker := p.watcher.GetMarkerFile(localPath)
	require.NotNil(t, marker)
	require.FileExists(t, filepath.Join(localPath, *marker))
}

func TestWidgetDataSuppressesOverdueWarningDuringBootGrace(t *testing.T) {
	localPath := filepath.Join(t.TempDir(), "sync")
	p := newTestPlugin([]config.RcloneRemoteConfig{
		{LocalPath: localPath, RemotePath: "remote:sync"},
	})
	p.watcher.TestSetOverdueStatus(localPath, time.Now().Add(-time.Hour))

	for _, tc := range []struct {
		name      string
		uptime    time.Duration
		wantCount int
	}{
		{name: "before grace expires", uptime: 5*time.Minute - time.Second, wantCount: 0},
		{name: "at grace boundary", uptime: 5 * time.Minute, wantCount: 1},
	} {
		t.Run(tc.name, func(t *testing.T) {
			p.systemUptime = func() (time.Duration, error) { return tc.uptime, nil }
			blocked, ok := p.WidgetData()[widgetKeyBlocked].([]string)
			require.True(t, ok, "blocked widget data should be a string list")
			require.Len(t, blocked, tc.wantCount)

			// watchers validates the published JSON, where a nil slice becomes
			// null and rejects the whole MyToolbox status.
			serialized, err := json.Marshal(p.WidgetData())
			require.NoError(t, err)
			var payload map[string]json.RawMessage
			require.NoError(t, json.Unmarshal(serialized, &payload))
			require.True(t, strings.HasPrefix(string(payload[widgetKeyBlocked]), "["),
				"blocked must serialize as a JSON array, got %s", payload[widgetKeyBlocked])
		})
	}
}

func TestWidgetDataReportsOnlyDefinitiveRemoteErrors(t *testing.T) {
	localPath := filepath.Join(t.TempDir(), "sync")
	newPluginWithStatus := func(status watcher.RemoteStatus) *RclonePlugin {
		p := newTestPlugin([]config.RcloneRemoteConfig{
			{LocalPath: localPath, RemotePath: "remote:sync"},
		})
		p.systemUptime = func() (time.Duration, error) { return time.Hour, nil }
		p.watcher.SetMenuStatus(localPath, status)
		return p
	}

	t.Run("transient failure is not reported", func(t *testing.T) {
		p := newPluginWithStatus(watcher.RemoteStatus{
			PathName: "sync", DisplayText: "sync: Failing (1/5) ⚠️", IsWarning: true,
		})
		_, ok := p.WidgetData()[widgetKeyRemoteErrors]
		require.False(t, ok, "transient failures must stay out of the widget")
	})

	t.Run("critical failure is reported", func(t *testing.T) {
		p := newPluginWithStatus(watcher.RemoteStatus{
			PathName: "sync", DisplayText: "sync: FAILED ❌", IsCriticalError: true,
		})
		errorsList, ok := p.WidgetData()[widgetKeyRemoteErrors].([]string)
		require.True(t, ok, "critical remote errors should be a string list")
		require.Equal(t, []string{"sync: FAILED ❌"}, errorsList)
	})

	t.Run("paused critical failure is not reported", func(t *testing.T) {
		p := newPluginWithStatus(watcher.RemoteStatus{
			PathName: "sync", DisplayText: "sync: AUTH ERROR", IsCriticalError: true, IsPaused: true,
		})
		_, ok := p.WidgetData()[widgetKeyRemoteErrors]
		require.False(t, ok, "a paused remote must not keep surfacing a stale error")
	})
}

func TestWidgetDataExportsShareLinksAndPerRemoteLatestFiles(t *testing.T) {
	repoPath := t.TempDir()
	linksDir := filepath.Join(repoPath, "rclone-links")
	testutil.MustMkdirAll(t, linksDir)
	record := links.Record{
		Remote: "example-remote:sync", RemotePath: "sync/movie.mkv", Target: "movie.mkv",
		URL: "https://example.com/share/1", CreatedAt: "2026-12-08T10:00:00Z",
	}
	serializedRecord, err := json.Marshal(record)
	require.NoError(t, err)
	require.NoError(t, os.WriteFile(filepath.Join(linksDir, "movie.json"), serializedRecord, 0o644))

	localPath := filepath.Join(t.TempDir(), "sync")
	p := newTestPlugin([]config.RcloneRemoteConfig{
		{LocalPath: localPath, RemotePath: "example-remote:sync"},
	})
	p.cfg.DotfilesRepoPath = repoPath
	p.systemUptime = func() (time.Duration, error) { return time.Hour, nil }
	p.watcher.TestSetOverdueStatus(localPath, time.Now().Add(-time.Hour))

	data := p.WidgetData()
	require.Equal(t, []links.Record{record}, data[widgetKeyLinks])

	remotes, ok := data[widgetKeyRemotes].([]map[string]any)
	require.True(t, ok, "remotes widget data should be a map list")
	require.Len(t, remotes, 1)
	// The widget reads latest_files as a list, and null would empty the section.
	require.Equal(t, []types.FileChange{}, remotes[0]["latest_files"])

	serialized, err := json.Marshal(data)
	require.NoError(t, err)
	require.Contains(t, string(serialized), `"links":[{`)
	require.Contains(t, string(serialized), `"latest_files":[]`)
}
