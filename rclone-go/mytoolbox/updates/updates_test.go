package updates

import (
	"context"
	"encoding/json"
	"errors"
	"net/http"
	"net/http/httptest"
	"os/exec"
	"path/filepath"
	"strings"
	"sync/atomic"
	"testing"
	"time"

	"github.com/actions-bot-builder/dotfiles/rclone-go/mytoolbox/config"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray"
	pluginapi "github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-plugin-api"
	"github.com/stretchr/testify/require"
)

func TestShouldNotifyPolicies(t *testing.T) {
	tests := []struct {
		name      string
		installed string
		latest    string
		policy    config.UpdatePolicy
		want      bool
	}{
		{name: "major ignores minor bump", installed: "1.69.1", latest: "1.73.0", policy: config.UpdatePolicyMajor, want: false},
		{name: "major ignores patch bump", installed: "1.69.1", latest: "1.69.5", policy: config.UpdatePolicyMajor, want: false},
		{name: "major notifies on major bump", installed: "1.73.0", latest: "2.0.0", policy: config.UpdatePolicyMajor, want: true},
		{name: "major strips arch pkgrel", installed: "1.4.2-1", latest: "1.4.2-3", policy: config.UpdatePolicyMajor, want: false},
		{name: "major detects arch epoch bump", installed: "1.4.2-1", latest: "1:1.4.2-1", policy: config.UpdatePolicyMajor, want: true},
		{name: "all notifies on minor bump", installed: "1.12.0", latest: "1.13.0", policy: config.UpdatePolicyAll, want: true},
		{name: "all notifies on arch pkgrel bump", installed: "1.12.0-1", latest: "1.12.0-1", policy: config.UpdatePolicyAll, want: false},
		{name: "all ignores identical versions", installed: "v1.12.0", latest: "1.12.0", policy: config.UpdatePolicyAll, want: false},
		{name: "all ignores downgrade", installed: "1.13.0", latest: "1.12.0", policy: config.UpdatePolicyAll, want: false},
		{name: "calver year ignores same year", installed: "2026.03.01", latest: "2026.11.15", policy: config.UpdatePolicyCalVerYear, want: false},
		{name: "calver year notifies on new year", installed: "2025.12.08", latest: "2026.01.05", policy: config.UpdatePolicyCalVerYear, want: true},
		{name: "missing installed stays quiet", installed: "", latest: "2.0.0", policy: config.UpdatePolicyAll, want: false},
	}

	for _, tc := range tests {
		t.Run(tc.name, func(t *testing.T) {
			require.Equal(t, tc.want, ShouldNotify(tc.installed, tc.latest, tc.policy))
		})
	}
}

func TestCheckerGitHubRelease(t *testing.T) {
	t.Setenv("GH_TOKEN", "")
	t.Setenv("GITHUB_TOKEN", "")
	var hits atomic.Int32
	srv := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		hits.Add(1)
		if r.URL.Path != "/repos/jtroo/kanata/releases/latest" {
			http.NotFound(w, r)
			return
		}
		_ = json.NewEncoder(w).Encode(map[string]any{
			"tag_name": "v1.13.0",
			"html_url": "https://github.com/jtroo/kanata/releases/tag/v1.13.0",
		})
	}))
	defer srv.Close()

	checker := NewChecker(t.TempDir(), srv.Client())
	checker.githubBase = srv.URL
	checker.runBash = func(_ context.Context, _ string) (string, int, error) {
		return "kanata 1.12.0\n", 0, nil
	}

	item := config.UpdateItem{
		Name:       "kanata",
		Source:     config.UpdateSourceGitHubRelease,
		Repo:       "jtroo/kanata",
		Policy:     config.UpdatePolicyAll,
		LocalCmd:   "kanata --version",
		LocalRegex: `([0-9]+\.[0-9]+\.[0-9]+)`,
		InstallCmd: "echo update",
	}

	res := checker.CheckAll(context.Background(), []config.UpdateItem{item})["kanata"]
	require.NoError(t, res.Err)
	require.Equal(t, "1.12.0", res.InstalledVersion)
	require.Equal(t, "1.13.0", res.LatestVersion)
	require.Equal(t, "https://github.com/jtroo/kanata/releases/tag/v1.13.0", res.ReleaseURL)

	require.Equal(t, int32(1), hits.Load())
}

func TestCheckerBatchesCheckupdatesAndYay(t *testing.T) {
	var checkupdatesCalls, yayCalls int
	checker := NewChecker(t.TempDir(), nil)
	checker.runCommand = func(_ context.Context, name string, args ...string) (string, int, error) {
		switch name {
		case "checkupdates":
			checkupdatesCalls++
			return "pipewire 1.4.0-1 -> 2.0.0-1\n", 0, nil
		case "yay":
			yayCalls++
			return "inputactions-kwin 0.5.0-1 -> 0.6.0-1\n", 0, nil
		case "pacman":
			if len(args) >= 2 && args[0] == "-Q" && args[1] == "linux-cachyos" {
				return "linux-cachyos 6.18.0-1\n", 0, nil
			}
			return "", 1, errors.New("not found")
		default:
			return "", 1, errors.New("unexpected command")
		}
	}

	items := []config.UpdateItem{
		{Name: "pipewire", Source: config.UpdateSourcePacman, Package: "pipewire", Policy: config.UpdatePolicyMajor, InstallCmd: "yay -Syu"},
		{Name: "kernel", Source: config.UpdateSourcePacman, Package: "linux-cachyos", Policy: config.UpdatePolicyMajor, InstallCmd: "yay -Syu"},
		{Name: "inputactions", Source: config.UpdateSourceAUR, Package: "inputactions-kwin", Policy: config.UpdatePolicyAll, InstallCmd: "yay -Syu"},
	}

	res := checker.CheckAll(context.Background(), items)
	require.Equal(t, 1, checkupdatesCalls)
	require.Equal(t, 1, yayCalls)

	require.NoError(t, res["pipewire"].Err)
	require.Equal(t, "1.4.0-1", res["pipewire"].InstalledVersion)
	require.Equal(t, "2.0.0-1", res["pipewire"].LatestVersion)

	require.NoError(t, res["kernel"].Err)
	require.Equal(t, "6.18.0-1", res["kernel"].InstalledVersion)
	require.Equal(t, "6.18.0-1", res["kernel"].LatestVersion)

	require.NoError(t, res["inputactions"].Err)
	require.Equal(t, "0.5.0-1", res["inputactions"].InstalledVersion)
	require.Equal(t, "0.6.0-1", res["inputactions"].LatestVersion)
}

func TestCheckerCheckupdatesExitCode2IsNoUpdates(t *testing.T) {
	checker := NewChecker(t.TempDir(), nil)
	checker.runCommand = func(_ context.Context, name string, args ...string) (string, int, error) {
		if name == "checkupdates" {
			return "", 2, errors.New("exit status 2")
		}
		if name == "pacman" && len(args) >= 2 {
			return args[1] + " 1.0.0-1\n", 0, nil
		}
		return "", 1, errors.New("unexpected")
	}

	items := []config.UpdateItem{
		{Name: "pipewire", Source: config.UpdateSourcePacman, Package: "pipewire", Policy: config.UpdatePolicyMajor, InstallCmd: "yay -Syu"},
	}
	res := checker.CheckAll(context.Background(), items)["pipewire"]
	require.NoError(t, res.Err)
	require.Equal(t, "1.0.0-1", res.InstalledVersion)
	require.Equal(t, "1.0.0-1", res.LatestVersion)
}

func TestCheckerPyPIAcceptsMetadataLargerThanOneMiB(t *testing.T) {
	body, err := json.Marshal(map[string]any{
		"info": map[string]any{
			"version":     "2026.11.23",
			"project_url": "https://github.com/yt-dlp/yt-dlp",
			"description": strings.Repeat("x", 1<<20),
		},
	})
	require.NoError(t, err)
	require.Greater(t, len(body), 1<<20)

	srv := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		if r.URL.Path != "/pypi/yt-dlp/json" {
			http.NotFound(w, r)
			return
		}
		w.Header().Set("Content-Type", "application/json")
		_, _ = w.Write(body)
	}))
	defer srv.Close()

	checker := NewChecker(t.TempDir(), srv.Client())
	checker.pypiBase = srv.URL
	version, releaseURL, err := checker.queryPyPI(context.Background(), "yt-dlp")
	require.NoError(t, err)
	require.Equal(t, "2026.11.23", version)
	require.Equal(t, "https://github.com/yt-dlp/yt-dlp", releaseURL)
}

func TestBuildTerminalScriptCoversBinaryChangePostInstallAndFollowLogs(t *testing.T) {
	item := config.UpdateItem{
		Name:            "kanata",
		InstallCmd:      "curl -fsSL https://example.com/kanata.zip -o /tmp/kanata.zip",
		ChangeCheckPath: "/home/testuser/bin with spaces/kanata",
		PostInstallCmd:  "systemctl --user restart kanata.service",
		FollowLogsCmd:   "journalctl --user -u kanata.service -n 50 -f",
	}

	script := buildTerminalScript(item, "1.12.0", "1.13.0")
	require.Contains(t, script, "sha256sum")
	require.Contains(t, script, "'/home/testuser/bin with spaces/kanata'")
	require.Contains(t, script, "if [[ \"$_upd_before\" != \"$_upd_after\" ]]; then")
	require.Contains(t, script, "systemctl --user restart kanata.service")
	require.Contains(t, script, "exec bash -c 'journalctl --user -u kanata.service -n 50 -f'")
	require.Contains(t, script, "read -r -p 'Press Enter to close terminal...'")
}

func TestBuildTerminalScriptWithChangeCheckPathAndNoPostInstallIsValidBash(t *testing.T) {
	item := config.UpdateItem{
		Name:            "yek",
		InstallCmd:      "echo installing yek",
		ChangeCheckPath: "/home/testuser/.local/bin/yek",
	}

	script := buildTerminalScript(item, "sha256:old", "sha256:new")
	require.NotContains(t, script, "then else")
	require.NotContains(t, script, "sha256sum")

	cmd := exec.CommandContext(t.Context(), "bash", "-n", "-c", script)
	out, err := cmd.CombinedOutput()
	require.NoError(t, err, "generated script failed bash -n: %s\n%s", out, script)
}

func TestUpdatesPluginDeduplicatesAndRunsToastInstallInTerminal(t *testing.T) {
	t.Setenv("XDG_DATA_HOME", t.TempDir())

	srv := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, _ *http.Request) {
		_ = json.NewEncoder(w).Encode(map[string]any{
			"tag_name": "v1.13.0",
			"html_url": "https://github.com/jtroo/kanata/releases/tag/v1.13.0",
		})
	}))
	defer srv.Close()

	cfg := config.DefaultConfig()
	cfg.Updates = config.UpdatesConfig{
		Enabled: true,
		Items: []config.UpdateItem{
			{
				Name:            "kanata",
				Source:          config.UpdateSourceGitHubRelease,
				Repo:            "jtroo/kanata",
				Policy:          config.UpdatePolicyAll,
				LocalCmd:        "kanata --version",
				InstallCmd:      "echo installing kanata",
				ChangeCheckPath: filepath.Join(t.TempDir(), "kanata"),
				PostInstallCmd:  "systemctl --user restart kanata.service",
				FollowLogsCmd:   "journalctl --user -u kanata.service -f",
			},
		},
	}

	p := NewUpdatesPlugin(&cfg)
	p.checker = NewChecker(t.TempDir(), srv.Client())
	p.checker.githubBase = srv.URL
	p.checker.runBash = func(_ context.Context, _ string) (string, int, error) {
		return "kanata 1.12.0", 0, nil
	}

	var notifyCount int
	var lastUrgency byte
	var lastActions []omnitray.NotificationAction
	p.sendNotify = func(title, body, _ string, urgency byte, _ time.Duration, actions []omnitray.NotificationAction) {
		notifyCount++
		lastUrgency = urgency
		lastActions = actions
		require.Contains(t, title, "kanata")
		require.Contains(t, body, "1.12.0 → 1.13.0")
	}

	var launchedScript string
	p.runTerminal = func(script string) error {
		launchedScript = script
		return nil
	}

	ctx, cancel := context.WithCancel(context.Background())
	defer cancel()

	p.checkOnce(ctx)
	require.Equal(t, 1, notifyCount)
	require.Equal(t, byte(2), lastUrgency)
	require.Len(t, lastActions, 3)
	require.Equal(t, notifyActionInstall, lastActions[0].Key)

	// A second startup-check call cannot run the check again.
	p.checkOnce(ctx)
	require.Equal(t, 1, notifyCount)

	// Available updates are delivered by toast only; they do not add a menu.
	require.Empty(t, p.MenuItems())
	require.Equal(t, pluginapi.IconNormal, p.IconContribution())

	// Clicking the toast Install action runs the terminal updater.
	lastActions[0].OnClick()
	require.Contains(t, launchedScript, "echo installing kanata")
	require.Contains(t, launchedScript, "systemctl --user restart kanata.service")

	// Skipping suppresses the pending version even across reload.
	lastActions[2].OnClick()
	require.Empty(t, p.MenuItems())

	reloaded := NewUpdatesPlugin(&cfg)
	require.Equal(t, "1.13.0", reloaded.states["kanata"].SkippedVersion)
}

func TestNotifyUpdateTruncatesSHA256DigestInToast(t *testing.T) {
	t.Setenv("XDG_DATA_HOME", t.TempDir())

	const (
		installed = "sha256:cb7732e8fa0daf51ebefeac155a677e61d2461b2420145ec11edcb973c280424"
		latest    = "sha256:ef473ff57f33c1779150637bb09e91b978d0e02c0bfc6256a764b0e62d9d0305"
	)

	require.Equal(t, "unknown", displayVersion("  "))
	require.Equal(t, "1.12.0", displayVersion("1.12.0"))
	require.Equal(t, "1:1.4.2-1", displayVersion("1:1.4.2-1"))
	require.Equal(t, "sha256:cb7732e…", displayVersion(installed))
	require.Equal(t, "sha256:ef473ff…", displayVersion(latest))

	cfg := config.DefaultConfig()
	cfg.Updates = config.UpdatesConfig{
		Enabled: true,
		Items: []config.UpdateItem{
			{
				Name:       "yek",
				Source:     config.UpdateSourceCommand,
				Policy:     config.UpdatePolicyAll,
				CheckCmd:   "echo ok",
				InstallCmd: "echo install",
			},
		},
	}

	p := NewUpdatesPlugin(&cfg)
	p.states["yek"] = ItemState{InstalledVersion: installed, LatestVersion: latest}

	var gotBody string
	var gotActions []omnitray.NotificationAction
	p.sendNotify = func(_, body, _ string, _ byte, _ time.Duration, actions []omnitray.NotificationAction) {
		gotBody = body
		gotActions = actions
	}

	p.notifyUpdate(cfg.Updates.Items[0], p.states["yek"])

	require.Equal(t, "sha256:cb7732e… → sha256:ef473ff… (all)", gotBody)
	require.Len(t, gotActions, 2)
	require.Equal(t, "Skip sha256:ef473ff…", gotActions[1].Label)

	gotActions[1].OnClick()
	require.Equal(t, latest, p.states["yek"].SkippedVersion)
}
