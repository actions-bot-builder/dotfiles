package config

import (
	"os"
	"path/filepath"
	"slices"
	"strings"
	"testing"
	"time"

	rcloneconfig "github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/config"
	"gopkg.in/yaml.v3"
)

func TestDefaultConfigPathUsesOnlyAnExplicitSyncRepository(t *testing.T) {
	home := t.TempDir()
	xdgConfig := filepath.Join(home, "xdg-config")
	t.Setenv("HOME", home)
	t.Setenv("XDG_CONFIG_HOME", xdgConfig)
	t.Setenv("DOTFILES_SYNC_REPO", "")

	if got, want := DotfilesSyncConfigPath(), ""; got != want {
		t.Fatalf("DotfilesSyncConfigPath() = %q, want empty with no configured repository", got)
	}
	if got, want := DefaultConfigPath(), filepath.Join(xdgConfig, appDirName, "config.yaml"); got != want {
		t.Fatalf("DefaultConfigPath() = %q, want XDG path %q", got, want)
	}

	syncRoot := filepath.Join(home, "shared-config")
	if err := os.MkdirAll(syncRoot, 0o755); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(filepath.Join(syncRoot, "config.yaml"), []byte("version: 1\n"), 0o600); err != nil {
		t.Fatal(err)
	}
	t.Setenv("DOTFILES_SYNC_REPO", syncRoot)
	if got, want := DefaultConfigPath(), filepath.Join(syncRoot, "config.yaml"); got != want {
		t.Fatalf("DefaultConfigPath() with explicit sync repo = %q, want %q", got, want)
	}
}

func TestLoadDoesNotValidateWatchlistSettings(t *testing.T) {
	path := filepath.Join(t.TempDir(), "config.yaml")
	if err := os.WriteFile(path, []byte("version: 1\nwatchlist:\n  lease_repo_path: []\n"), 0o644); err != nil {
		t.Fatal(err)
	}
	if _, err := Load(path); err != nil {
		t.Fatalf("toolbox must load independently of watchlist settings: %v", err)
	}
}

func TestLoadParsesHackerNewsConfig(t *testing.T) {
	if !DefaultConfig().HackerNews.Enabled {
		t.Fatal("Hacker News plugin must default to enabled")
	}
	tmp := t.TempDir()
	home := filepath.Join(tmp, "home")
	t.Setenv("HOME", home)
	t.Setenv("XDG_CONFIG_HOME", filepath.Join(tmp, "xdg-config"))
	t.Setenv("XDG_CACHE_HOME", filepath.Join(tmp, "xdg-cache"))
	if err := os.MkdirAll(home, 0o755); err != nil {
		t.Fatal(err)
	}

	configPath := filepath.Join(tmp, "config.yaml")
	if err := os.WriteFile(configPath, []byte("version: 1\nhackernews:\n  enabled: false\n"), 0o644); err != nil {
		t.Fatal(err)
	}
	cfg, err := Load(configPath)
	if err != nil {
		t.Fatalf("Load() failed: %v", err)
	}
	if cfg.HackerNews.Enabled {
		t.Fatal("hackernews.enabled = true, want false")
	}

	legacyPath := filepath.Join(tmp, "legacy.yaml")
	if err := os.WriteFile(legacyPath, []byte("version: 1\n"), 0o644); err != nil {
		t.Fatal(err)
	}
	legacy, err := Load(legacyPath)
	if err != nil {
		t.Fatalf("Load() failed without hackernews section: %v", err)
	}
	if !legacy.HackerNews.Enabled {
		t.Fatal("config without hackernews section must keep the plugin enabled")
	}
}

func TestLoadParsesRSSConfig(t *testing.T) {
	if defaults := DefaultConfig(); !defaults.RSS.Enabled || defaults.RSS.PollingInterval != DefaultRSSPollingInterval {
		t.Fatalf("rss defaults = %+v, want enabled with %v interval", defaults.RSS, DefaultRSSPollingInterval)
	}
	tmp := t.TempDir()
	t.Setenv("HOME", filepath.Join(tmp, "home"))
	t.Setenv("XDG_CONFIG_HOME", filepath.Join(tmp, "xdg-config"))
	t.Setenv("XDG_CACHE_HOME", filepath.Join(tmp, "xdg-cache"))
	if err := os.MkdirAll(filepath.Join(tmp, "home"), 0o755); err != nil {
		t.Fatal(err)
	}

	configPath := filepath.Join(tmp, "config.yaml")
	data := strings.Join([]string{
		"version: 1",
		"rss:",
		"  polling_interval: 20m",
		"  exclude_words:",
		"    - '  noise+[x]  '",
		"    - ''",
		"  highlight_words:",
		"    - alert",
		"  sources:",
		"    - name: Example Feed",
		"      url: https://example.com/feed.xml",
		"    - https://example.org/atom.xml",
	}, "\n")
	if err := os.WriteFile(configPath, []byte(data), 0o644); err != nil {
		t.Fatal(err)
	}
	cfg, err := Load(configPath)
	if err != nil {
		t.Fatalf("Load() failed: %v", err)
	}
	if !cfg.RSS.Enabled {
		t.Fatal("rss.enabled = false, want default true")
	}
	if cfg.RSS.PollingInterval != 20*time.Minute {
		t.Fatalf("rss.polling_interval = %v, want 20m", cfg.RSS.PollingInterval)
	}
	wantSources := []RSSSource{
		{Name: "Example Feed", URL: "https://example.com/feed.xml"},
		{URL: "https://example.org/atom.xml"},
	}
	if !slices.Equal(cfg.RSS.Sources, wantSources) {
		t.Fatalf("rss.sources = %+v, want %+v", cfg.RSS.Sources, wantSources)
	}
	if !slices.Equal(cfg.RSS.ExcludeWords, []string{"  noise+[x]  "}) {
		t.Fatalf("rss.exclude_words = %#v, want the exact configured string", cfg.RSS.ExcludeWords)
	}
	if !slices.Equal(cfg.RSS.HighlightWords, []string{"alert"}) {
		t.Fatalf("rss.highlight_words = %+v, want [alert]", cfg.RSS.HighlightWords)
	}

	disabledPath := filepath.Join(tmp, "disabled.yaml")
	if err := os.WriteFile(disabledPath, []byte("version: 1\nrss:\n  enabled: false\n"), 0o644); err != nil {
		t.Fatal(err)
	}
	disabled, err := Load(disabledPath)
	if err != nil {
		t.Fatalf("Load() disabled failed: %v", err)
	}
	if disabled.RSS.Enabled {
		t.Fatal("rss.enabled = true, want false")
	}
	if disabled.RSS.PollingInterval != DefaultRSSPollingInterval {
		t.Fatalf("rss default polling_interval = %v, want %v", disabled.RSS.PollingInterval, DefaultRSSPollingInterval)
	}

	legacyPath := filepath.Join(tmp, "legacy.yaml")
	if err := os.WriteFile(legacyPath, []byte("version: 1\n"), 0o644); err != nil {
		t.Fatal(err)
	}
	legacy, err := Load(legacyPath)
	if err != nil {
		t.Fatalf("Load() legacy failed: %v", err)
	}
	if !legacy.RSS.Enabled || len(legacy.RSS.Sources) != 0 {
		t.Fatalf("legacy rss config = %+v, want enabled with no sources", legacy.RSS)
	}
}

func TestLoadRejectsInvalidRSSSources(t *testing.T) {
	tests := []struct {
		name   string
		source string
	}{
		{name: "empty-mapping-url", source: "    - url: ''\n"},
		{name: "empty-scalar-url", source: "    - ''\n"},
		{name: "non-http-scheme", source: "    - url: 'ftp://example.com/feed'\n"},
		{name: "relative-url", source: "    - url: 'not a url'\n"},
		{name: "invalid-source-name", source: "    - https://example.com/a\n      name: [bad]\n"},
	}
	for _, tc := range tests {
		t.Run(tc.name, func(t *testing.T) {
			path := filepath.Join(t.TempDir(), "config.yaml")
			data := "version: 1\nrss:\n  sources:\n" + tc.source
			if err := os.WriteFile(path, []byte(data), 0o644); err != nil {
				t.Fatal(err)
			}
			if _, err := Load(path); err == nil {
				t.Fatal("expected invalid RSS source to fail loading")
			}
		})
	}
}

func TestRSSConfigEffectivePollingInterval(t *testing.T) {
	tests := []struct {
		name     string
		interval time.Duration
		want     time.Duration
	}{
		{name: "zero-uses-default", interval: 0, want: DefaultRSSPollingInterval},
		{name: "negative-uses-default", interval: -time.Minute, want: DefaultRSSPollingInterval},
		{name: "positive-kept", interval: 20 * time.Minute, want: 20 * time.Minute},
	}
	for _, tc := range tests {
		t.Run(tc.name, func(t *testing.T) {
			cfg := RSSConfig{PollingInterval: tc.interval}
			if got := cfg.EffectivePollingInterval(); got != tc.want {
				t.Fatalf("EffectivePollingInterval() = %v, want %v", got, tc.want)
			}
		})
	}
}

func TestRSSConfigValidate(t *testing.T) {
	tests := []struct {
		name    string
		sources []RSSSource
		want    string
	}{
		{name: "empty-config", sources: nil, want: ""},
		{
			name:    "https-source",
			sources: []RSSSource{{Name: "Example", URL: "https://example.com/feed.xml"}},
			want:    "",
		},
		{
			name:    "http-source-with-port-and-path",
			sources: []RSSSource{{URL: "http://127.0.0.1:8080/feed.xml"}},
			want:    "",
		},
		{
			name:    "empty-url",
			sources: []RSSSource{{Name: "Example", URL: "  "}},
			want:    "rss.sources[0].url must not be empty",
		},
		{
			name:    "non-http-scheme",
			sources: []RSSSource{{URL: "ftp://example.com/feed"}},
			want:    "must be an http or https URL",
		},
		{
			name:    "relative-url",
			sources: []RSSSource{{URL: "/feed.xml"}},
			want:    "must be an http or https URL",
		},
		{
			name:    "missing-host",
			sources: []RSSSource{{URL: "https:///feed.xml"}},
			want:    "must be an http or https URL",
		},
		{
			name:    "malformed-url",
			sources: []RSSSource{{URL: "http://[::1"}},
			want:    "must be an http or https URL",
		},
		{
			name:    "reports-first-invalid-index",
			sources: []RSSSource{{URL: "https://example.com/feed.xml"}, {URL: "ftp://example.org/feed"}},
			want:    "rss.sources[1].url",
		},
	}
	for _, tc := range tests {
		t.Run(tc.name, func(t *testing.T) {
			err := (RSSConfig{Sources: tc.sources}).Validate()
			if tc.want == "" {
				if err != nil {
					t.Fatalf("Validate() error = %v, want nil", err)
				}
				return
			}
			if err == nil || !strings.Contains(err.Error(), tc.want) {
				t.Fatalf("Validate() error = %v, want substring %q", err, tc.want)
			}
		})
	}
}

func TestLoadParsesL4D2PollingMinutes(t *testing.T) {
	tmp := t.TempDir()
	home := filepath.Join(tmp, "home")
	t.Setenv("HOME", home)
	t.Setenv("XDG_CONFIG_HOME", filepath.Join(tmp, "xdg-config"))
	t.Setenv("XDG_CACHE_HOME", filepath.Join(tmp, "xdg-cache"))
	if err := os.MkdirAll(home, 0o755); err != nil {
		t.Fatal(err)
	}

	configPath := filepath.Join(tmp, "config.yaml")
	if err := os.WriteFile(configPath, []byte("version: 1\nl4d2:\n  polling_minutes: 5\n"), 0o644); err != nil {
		t.Fatal(err)
	}

	cfg, err := Load(configPath)
	if err != nil {
		t.Fatalf("Load() failed: %v", err)
	}
	if cfg.L4D2.PollingMinutes != 5 {
		t.Fatalf("l4d2.polling_minutes = %d, want 5", cfg.L4D2.PollingMinutes)
	}
	if got, want := cfg.L4D2.PollingInterval(), 5*time.Minute; got != want {
		t.Fatalf("l4d2 polling interval = %v, want %v", got, want)
	}
}

func TestLoadRecordsResolvedConfigPathAndRemoteIndexes(t *testing.T) {
	configPath := filepath.Join(t.TempDir(), "settings.yaml")
	contents := "version: 1\n" +
		"app:\n  status_dir: /tmp/mytoolbox-test-status\n" +
		"rclone_watcher:\n  remotes:\n" +
		"    - path: /tmp/first\n      remote: first:sync/\n" +
		"    - path: /tmp/second\n      remote: second:sync/\n"
	if err := os.WriteFile(configPath, []byte(contents), 0o600); err != nil {
		t.Fatal(err)
	}

	cfg, err := Load(configPath)
	if err != nil {
		t.Fatalf("Load() failed: %v", err)
	}
	resolved, err := filepath.EvalSymlinks(configPath)
	if err != nil {
		t.Fatal(err)
	}
	if cfg.ConfigPath != resolved {
		t.Fatalf("ConfigPath = %q, want resolved path %q", cfg.ConfigPath, resolved)
	}
	if len(cfg.RcloneWatcher.Remotes) != 2 {
		t.Fatalf("expected two loaded remotes, got %d", len(cfg.RcloneWatcher.Remotes))
	}
	for index, remote := range cfg.RcloneWatcher.Remotes {
		if remote.ConfigIndex != index {
			t.Errorf("remote %d ConfigIndex = %d", index, remote.ConfigIndex)
		}
		if remote.ConfigLocalPath != []string{"/tmp/first", "/tmp/second"}[index] {
			t.Errorf("remote %d ConfigLocalPath = %q", index, remote.ConfigLocalPath)
		}
		if remote.ConfigRemotePath != []string{"first:sync/", "second:sync/"}[index] {
			t.Errorf("remote %d ConfigRemotePath = %q", index, remote.ConfigRemotePath)
		}
	}

	rcloneCfg, err := InitRcloneConfig(cfg)
	if err != nil {
		t.Fatalf("InitRcloneConfig() failed: %v", err)
	}
	if rcloneCfg.ConfigPath != cfg.ConfigPath {
		t.Fatalf("export config path = %q, want %q", rcloneCfg.ConfigPath, cfg.ConfigPath)
	}
}

func TestRemoteConfigIdentityPreservesUnoverriddenHostValues(t *testing.T) {
	hostname, err := os.Hostname()
	if err != nil {
		t.Fatal(err)
	}
	remote := yamlRemote{
		Path:   "~/OneDrive",
		Remote: "onedrive:",
		HostOverrides: map[string]*yamlRemoteOverride{
			hostname: {Path: "/mount/data/OneDrive", Remote: "onedrive:Documents/"},
		},
	}
	watcherConfig := rcloneconfig.DefaultRcloneWatcherConfig()
	loadRcloneWatcher(&watcherConfig, yamlRcloneWatcherConfig{Remotes: []yamlRemote{remote}}, hostname)
	if len(watcherConfig.Remotes) != 1 {
		t.Fatalf("expected one host-specific remote, got %d", len(watcherConfig.Remotes))
	}
	loaded := watcherConfig.Remotes[0]
	if loaded.LocalPath != "/mount/data/OneDrive" || loaded.RemotePath != "onedrive:Documents/" {
		t.Fatalf("host overrides were not applied: %+v", loaded)
	}
	if loaded.ConfigLocalPath != "~/OneDrive" || loaded.ConfigRemotePath != "onedrive:" {
		t.Fatalf("original config identity was lost: %+v", loaded)
	}
}

func TestValidateRejectsDuplicateRemotePaths(t *testing.T) {
	cfg := DefaultConfig()
	cfg.RcloneWatcher.Remotes = []rcloneconfig.RcloneRemoteConfig{
		{LocalPath: "/tmp/music", RemotePath: "example-remote:music"},
		{LocalPath: "/tmp/music", RemotePath: "drive:music"},
	}

	err := cfg.Validate()
	if err == nil {
		t.Fatal("expected duplicate remote paths to fail validation")
	}
	if !strings.Contains(err.Error(), `duplicates "/tmp/music"`) {
		t.Fatalf("expected duplicate-path error, got %v", err)
	}
}

func TestValidateRejectsMalformedQuickActionCommand(t *testing.T) {
	cfg := DefaultConfig()
	cfg.QuickActions = []QuickAction{{
		Label:   "Broken",
		Command: "printf 'oops'\nrm -rf /",
	}}

	err := cfg.Validate()
	if err == nil {
		t.Fatal("expected malformed quick action command to fail validation")
	}
	if !strings.Contains(err.Error(), "quick_actions[0].command") {
		t.Fatalf("expected quick action validation error, got %v", err)
	}
}

func TestValidateRejectsEnabledDotfilesWatcherWithoutRepoPath(t *testing.T) {
	cfg := DefaultConfig()
	cfg.DotfilesWatcher.Enabled = true
	cfg.DotfilesWatcher.RepoPath = "  "

	err := cfg.Validate()
	if err == nil {
		t.Fatal("expected missing dotfiles repo path to fail validation")
	}
	if !strings.Contains(err.Error(), "dotfiles_watcher.repo_path") {
		t.Fatalf("expected dotfiles watcher validation error, got %v", err)
	}
}

func TestValidateRejectsBackupJobsWithInvalidStructure(t *testing.T) {
	tests := []struct {
		name   string
		config BackupConfig
		want   string
	}{
		{
			name:   "enabled without jobs",
			config: BackupConfig{Enabled: true},
			want:   "backup.enabled requires at least one backup.jobs entry",
		},
		{
			name: "missing name",
			config: BackupConfig{Jobs: []BackupJob{
				{Source: "/tmp/a", Destination: "/tmp/b"},
			}},
			want: "backup.jobs[0].name",
		},
		{
			name: "duplicate names",
			config: BackupConfig{Jobs: []BackupJob{
				{Name: "bookmarks", Source: "/tmp/a", Destination: "/tmp/b"},
				{Name: "bookmarks", Source: "/tmp/c", Destination: "/tmp/d"},
			}},
			want: `duplicated`,
		},
		{
			name: "same source and destination",
			config: BackupConfig{Jobs: []BackupJob{
				{Name: "bookmarks", Source: "/tmp/a", Destination: "/tmp/a"},
			}},
			want: "must differ",
		},
		{
			name: "unknown strategy",
			config: BackupConfig{Jobs: []BackupJob{
				{Name: "bookmarks", Source: "/tmp/a", Destination: "/tmp/b", Strategy: "mtimes"},
			}},
			want: "strategy \"mtimes\"",
		},
		{
			name: "empty hostname",
			config: BackupConfig{Jobs: []BackupJob{
				{Name: "bookmarks", Source: "/tmp/a", Destination: "/tmp/b", Hostnames: []string{" "}},
			}},
			want: "hostnames must not contain empty entries",
		},
		{
			name: "duplicate hostnames",
			config: BackupConfig{Jobs: []BackupJob{
				{Name: "bookmarks", Source: "/tmp/a", Destination: "/tmp/b", Hostnames: []string{"host-a", "Host-A"}},
			}},
			want: `hostnames contains "Host-A" more than once`,
		},
		{
			name: "shared destination between jobs",
			config: BackupConfig{Jobs: []BackupJob{
				{Name: "bookmarks", Source: "/tmp/a", Destination: "/tmp/synced/Bookmarks"},
				{Name: "bookmarks-copy", Source: "/tmp/c", Destination: "/tmp/synced/Bookmarks"},
			}},
			want: `collides with backup job "bookmarks"`,
		},
		{
			name: "shared destination between hostnames of one job",
			config: BackupConfig{Jobs: []BackupJob{
				{Name: "bookmarks", Source: "/tmp/a", Destination: "/tmp/synced/Bookmarks", Hostnames: []string{"host-a", "host-b"}},
			}},
			want: `is the same for hostnames "host-a" and "host-b"`,
		},
		{
			name: "per-host destination collides with global destination",
			config: BackupConfig{Jobs: []BackupJob{
				{Name: "bookmarks", Source: "/tmp/a", Destination: "/tmp/synced/{hostname}/Bookmarks"},
				{Name: "bookmarks-host-a", Source: "/tmp/c", Destination: "/tmp/synced/host-a/Bookmarks", Hostnames: []string{"host-a"}},
			}},
			want: "collides with backup job",
		},
	}

	for _, tc := range tests {
		t.Run(tc.name, func(t *testing.T) {
			err := tc.config.Validate()
			if err == nil {
				t.Fatalf("expected %s to fail validation", tc.name)
			}
			if !strings.Contains(err.Error(), tc.want) {
				t.Fatalf("validation error = %v, want it to contain %q", err, tc.want)
			}
		})
	}
}

// Hostname-scoped jobs may share a destination pattern only when the
// "{hostname}" placeholder keeps the resolved paths apart.
func TestValidateAcceptsDistinctBackupDestinationsPerHostname(t *testing.T) {
	tests := []struct {
		name   string
		config BackupConfig
	}{
		{
			name: "per-host destinations",
			config: BackupConfig{Enabled: true, Jobs: []BackupJob{
				{Name: "bookmarks", Source: "~/.config/chrome/Bookmarks", Destination: "/tmp/synced/{hostname}/Bookmarks", Hostnames: []string{"host-a", "host-b"}},
				{Name: "notes", Source: "~/notes.txt", Destination: "/tmp/synced/{hostname}/notes.txt", Hostnames: []string{"host-a"}},
				{Name: "global", Source: "~/global.txt", Destination: "/tmp/synced/global.txt"},
			}},
		},
		{
			name: "global job with placeholder next to scoped jobs",
			config: BackupConfig{Enabled: true, Jobs: []BackupJob{
				{Name: "bookmarks", Source: "/tmp/a/Bookmarks", Destination: "/tmp/synced/{hostname}/Bookmarks"},
				{Name: "notes", Source: "/tmp/notes.txt", Destination: "/tmp/synced/host-a/notes.txt", Hostnames: []string{"host-a"}},
			}},
		},
		{
			name: "unresolved placeholder stays one destination",
			config: BackupConfig{Enabled: true, Jobs: []BackupJob{
				{Name: "bookmarks", Source: "/tmp/a/Bookmarks", Destination: "/tmp/synced/{hostname}/Bookmarks"},
				{Name: "notes", Source: "/tmp/notes.txt", Destination: "/tmp/synced/notes.txt"},
			}},
		},
	}

	for _, tc := range tests {
		t.Run(tc.name, func(t *testing.T) {
			if err := tc.config.Validate(); err != nil {
				t.Fatalf("Validate() = %v, want nil", err)
			}
		})
	}
}

func TestBackupJobAppliesToHostname(t *testing.T) {
	global := BackupJob{Name: "global", Source: "/tmp/a", Destination: "/tmp/b"}
	if !global.AppliesTo("any-host") {
		t.Fatal("a job without hostnames must run on every host")
	}

	scoped := BackupJob{Name: "scoped", Source: "/tmp/a", Destination: "/tmp/b", Hostnames: []string{"host-a", "host-b"}}
	if !scoped.AppliesTo("host-a") {
		t.Fatal("expected the job to run on a listed hostname")
	}
	if !scoped.AppliesTo(" Host-A ") {
		t.Fatal("expected hostname matching to ignore case and surrounding spaces")
	}
	if scoped.AppliesTo("host-c") {
		t.Fatal("expected the job to be skipped on an unlisted hostname")
	}
}

func TestBackupJobForHostnameExpandsPlaceholder(t *testing.T) {
	job := BackupJob{
		Name:        "bookmarks",
		Source:      "~/.config/chrome/{hostname}/Bookmarks",
		Destination: "~/sync-root/{hostname}/chrome/Bookmarks",
	}

	expanded := job.ForHostname("host-a")
	if expanded.Source != "~/.config/chrome/host-a/Bookmarks" {
		t.Fatalf("expanded source = %q", expanded.Source)
	}
	if expanded.Destination != "~/sync-root/host-a/chrome/Bookmarks" {
		t.Fatalf("expanded destination = %q", expanded.Destination)
	}
	if job.Destination != "~/sync-root/{hostname}/chrome/Bookmarks" {
		t.Fatalf("ForHostname must not mutate the configured job, destination = %q", job.Destination)
	}

	noPlaceholder := BackupJob{Name: "notes", Source: "~/notes.txt", Destination: "~/notes.txt.copy"}.ForHostname("host-a")
	if noPlaceholder.Destination != "~/notes.txt.copy" {
		t.Fatalf("destination without placeholder changed to %q", noPlaceholder.Destination)
	}
}

func TestLoadParsesBackupJobHostnames(t *testing.T) {
	tmp := t.TempDir()
	home := filepath.Join(tmp, "home")
	t.Setenv("HOME", home)
	if err := os.MkdirAll(home, 0o755); err != nil {
		t.Fatalf("failed to create fake HOME: %v", err)
	}

	configPath := filepath.Join(tmp, "config.yaml")
	data := strings.Join([]string{
		"version: 1",
		"app:",
		"  status_dir: /tmp/status",
		"backup:",
		"  enabled: true",
		"  jobs:",
		"    - name: \"Chrome bookmarks\"",
		"      source: \"~/.config/google-chrome/Default/Bookmarks\"",
		"      destination: \"~/sync-root/shared-config/{hostname}/chrome/Bookmarks\"",
		"      strategy: json_root_checksum",
		"      hostnames:",
		"        - \"host-a\"",
		"        - \"host-b\"",
	}, "\n")
	if err := os.WriteFile(configPath, []byte(data), 0o644); err != nil {
		t.Fatalf("failed to write config: %v", err)
	}

	cfg, err := Load(configPath)
	if err != nil {
		t.Fatalf("Load() failed: %v", err)
	}
	if len(cfg.Backup.Jobs) != 1 {
		t.Fatalf("expected 1 backup job, got %d", len(cfg.Backup.Jobs))
	}

	job := cfg.Backup.Jobs[0]
	if want := []string{"host-a", "host-b"}; !slices.Equal(job.Hostnames, want) {
		t.Fatalf("hostnames = %v, want %v", job.Hostnames, want)
	}
	// The placeholder is resolved per machine when the job starts, not at load.
	wantDestination := filepath.Join(home, "sync-root", "shared-config", BackupHostnamePlaceholder, "chrome", "Bookmarks")
	if job.Destination != wantDestination {
		t.Fatalf("destination = %q, want %q", job.Destination, wantDestination)
	}
}

// Collisions are rejected while loading so a config shared between machines
// cannot silently make two jobs fight over one destination file.
func TestLoadRejectsCollidingBackupDestinations(t *testing.T) {
	tmp := t.TempDir()
	home := filepath.Join(tmp, "home")
	t.Setenv("HOME", home)
	if err := os.MkdirAll(home, 0o755); err != nil {
		t.Fatalf("failed to create fake HOME: %v", err)
	}

	configPath := filepath.Join(tmp, "config.yaml")
	data := strings.Join([]string{
		"version: 1",
		"app:",
		"  status_dir: /tmp/status",
		"backup:",
		"  enabled: true",
		"  jobs:",
		"    - name: \"Chrome bookmarks\"",
		"      source: \"~/Bookmarks\"",
		"      destination: \"~/sync-root/chrome/Bookmarks\"",
		"      hostnames:",
		"        - \"host-a\"",
		"        - \"host-b\"",
	}, "\n")
	if err := os.WriteFile(configPath, []byte(data), 0o644); err != nil {
		t.Fatalf("failed to write config: %v", err)
	}

	_, err := Load(configPath)
	if err == nil {
		t.Fatal("expected a destination shared by two hostnames to fail loading")
	}
	if !strings.Contains(err.Error(), "is the same for hostnames") {
		t.Fatalf("expected a per-hostname collision error, got %v", err)
	}
}

func TestLoadParsesBackupJobs(t *testing.T) {
	tmp := t.TempDir()
	home := filepath.Join(tmp, "home")
	t.Setenv("HOME", home)
	if err := os.MkdirAll(home, 0o755); err != nil {
		t.Fatalf("failed to create fake HOME: %v", err)
	}

	configPath := filepath.Join(tmp, "config.yaml")
	data := strings.Join([]string{
		"version: 1",
		"app:",
		"  status_dir: /tmp/status",
		"backup:",
		"  enabled: true",
		"  jobs:",
		"    - name: \"Chrome bookmarks\"",
		"      source: \"~/.config/google-chrome/Default/Bookmarks\"",
		"      destination: \"~/sync-root/shared-config/chrome/Bookmarks\"",
		"      strategy: json_root_checksum",
		"      debounce: 3s",
		"    - name: \"Notes\"",
		"      source: \"~/notes.txt\"",
		"      destination: \"~/notes.txt.copy\"",
	}, "\n")
	if err := os.WriteFile(configPath, []byte(data), 0o644); err != nil {
		t.Fatalf("failed to write config: %v", err)
	}

	cfg, err := Load(configPath)
	if err != nil {
		t.Fatalf("Load() failed: %v", err)
	}
	if !cfg.Backup.Enabled {
		t.Fatal("expected backup to be enabled")
	}
	if len(cfg.Backup.Jobs) != 2 {
		t.Fatalf("expected 2 backup jobs, got %d", len(cfg.Backup.Jobs))
	}

	bookmarks := cfg.Backup.Jobs[0]
	wantSource := filepath.Join(home, ".config", "google-chrome", "Default", "Bookmarks")
	wantDestination := filepath.Join(home, "sync-root", "shared-config", "chrome", "Bookmarks")
	if bookmarks.Source != wantSource {
		t.Fatalf("bookmarks source = %q, want %q", bookmarks.Source, wantSource)
	}
	if bookmarks.Destination != wantDestination {
		t.Fatalf("bookmarks destination = %q, want %q", bookmarks.Destination, wantDestination)
	}
	if bookmarks.Strategy != BackupStrategyJSONRootChecksum {
		t.Fatalf("bookmarks strategy = %q, want %q", bookmarks.Strategy, BackupStrategyJSONRootChecksum)
	}
	if bookmarks.Debounce != 3*time.Second {
		t.Fatalf("bookmarks debounce = %v, want 3s", bookmarks.Debounce)
	}

	notes := cfg.Backup.Jobs[1]
	if notes.Strategy != BackupStrategySHA256 {
		t.Fatalf("default strategy = %q, want %q", notes.Strategy, BackupStrategySHA256)
	}
	if notes.Debounce != DefaultBackupDebounce {
		t.Fatalf("default debounce = %v, want 1s", notes.Debounce)
	}
}

func TestSetIconFieldsRejectsUnknownKeys(t *testing.T) {
	icons := DefaultConfig().Icons
	err := setIconFields(&icons, map[string]string{"unknown_icon": "test"})
	if err == nil {
		t.Fatal("expected unknown icon key to fail validation")
	}
	if !strings.Contains(err.Error(), "unknown icon keys") {
		t.Fatalf("expected unknown icon key error, got %v", err)
	}
}

func TestInitRcloneConfigRejectsInvalidDerivedConfig(t *testing.T) {
	cfg := DefaultConfig()
	cfg.App.StatusDir = ""

	_, err := InitRcloneConfig(&cfg)
	if err == nil {
		t.Fatal("expected invalid derived rclone config to fail")
	}
	if !strings.Contains(err.Error(), "status_dir must not be empty") {
		t.Fatalf("expected status_dir validation error, got %v", err)
	}
}

func TestInitRcloneConfigCarriesDotfilesRepoPath(t *testing.T) {
	cfg := DefaultConfig()
	cfg.DotfilesWatcher.RepoPath = "/home/user/Repos/github.com/user/shared-config"

	rc, err := InitRcloneConfig(&cfg)
	if err != nil {
		t.Fatal(err)
	}
	if rc.DotfilesRepoPath != cfg.DotfilesWatcher.RepoPath {
		t.Fatalf("dotfiles repo path = %q, want %q", rc.DotfilesRepoPath, cfg.DotfilesWatcher.RepoPath)
	}
}

func TestValidateQuickActionCommandRejectsControlCharacters(t *testing.T) {
	err := ValidateQuickActionCommand("echo hi\x00")
	if err == nil {
		t.Fatal("expected control character to fail validation")
	}
	if !strings.Contains(err.Error(), "must not contain control") {
		t.Fatalf("expected control-character validation error, got %v", err)
	}
}

func TestValidateQuickActionCommandRejectsUnknownExecutable(t *testing.T) {
	err := ValidateQuickActionCommand("__definitely_missing_quick_action__ --help")
	if err == nil {
		t.Fatal("expected unknown executable to fail validation")
	}
	if !strings.Contains(err.Error(), "unknown command") {
		t.Fatalf("expected unknown-command validation error, got %v", err)
	}
}

func TestValidateQuickActionCommandAllowsShellBuiltins(t *testing.T) {
	if err := ValidateQuickActionCommand("cd ~/projects && pwd"); err != nil {
		t.Fatalf("expected shell builtin command to be allowed, got %v", err)
	}
}

func TestLoadAcceptsDurationStringsAndNumericChatID(t *testing.T) {
	tmp := t.TempDir()
	home := filepath.Join(tmp, "home")
	t.Setenv("HOME", home)
	t.Setenv("XDG_CONFIG_HOME", filepath.Join(tmp, "xdg-config"))
	t.Setenv("XDG_CACHE_HOME", filepath.Join(tmp, "xdg-cache"))
	if err := os.MkdirAll(home, 0o755); err != nil {
		t.Fatalf("failed to create fake HOME: %v", err)
	}

	configPath := filepath.Join(tmp, "config.yaml")
	data := strings.Join([]string{
		"version: 1",
		"twitch_notifier:",
		"  enabled: true",
		"  polling_interval: 45s",
		"telegram:",
		"  chat_id: 123456789",
		"rclone_watcher:",
		"  min_sync_delay: 30s",
		"  debounce: 7s",
		"  periodic_sync: 5m",
		"  remotes:",
		"    - path: ~/sync",
		"      remote: example-remote:sync",
		"      min_sync_delay: 45s",
	}, "\n")
	if err := os.WriteFile(configPath, []byte(data), 0o644); err != nil {
		t.Fatalf("failed to write config: %v", err)
	}

	cfg, err := Load(configPath)
	if err != nil {
		t.Fatalf("Load() failed: %v", err)
	}
	if cfg.TwitchNotifier.PollingInterval != 45*time.Second {
		t.Fatalf("expected 45s polling interval, got %v", cfg.TwitchNotifier.PollingInterval)
	}
	if cfg.Telegram.ChatID != "123456789" {
		t.Fatalf("expected numeric chat ID to be coerced to string, got %q", cfg.Telegram.ChatID)
	}
	if cfg.RcloneWatcher.MinSyncDelay != 30*time.Second {
		t.Fatalf("expected min_sync_delay 30s, got %v", cfg.RcloneWatcher.MinSyncDelay)
	}
	if cfg.RcloneWatcher.DebounceInterval != 7*time.Second {
		t.Fatalf("expected debounce 7s, got %v", cfg.RcloneWatcher.DebounceInterval)
	}
	if cfg.RcloneWatcher.PeriodicSyncInterval != 5*time.Minute {
		t.Fatalf("expected periodic_sync 5m, got %v", cfg.RcloneWatcher.PeriodicSyncInterval)
	}
	if len(cfg.RcloneWatcher.Remotes) != 1 {
		t.Fatalf("expected one remote, got %d", len(cfg.RcloneWatcher.Remotes))
	}
	if cfg.RcloneWatcher.Remotes[0].Overrides.MinSyncDelay == nil || *cfg.RcloneWatcher.Remotes[0].Overrides.MinSyncDelay != 45*time.Second {
		t.Fatalf("expected remote min_sync_delay override 45, got %v", cfg.RcloneWatcher.Remotes[0].Overrides.MinSyncDelay)
	}
}

func TestLoadParsesTwitchChannelNotifyOptions(t *testing.T) {
	tmp := t.TempDir()
	home := filepath.Join(tmp, "home")
	t.Setenv("HOME", home)
	t.Setenv("XDG_CONFIG_HOME", filepath.Join(tmp, "xdg-config"))
	t.Setenv("XDG_CACHE_HOME", filepath.Join(tmp, "xdg-cache"))
	if err := os.MkdirAll(home, 0o755); err != nil {
		t.Fatalf("failed to create fake HOME: %v", err)
	}

	configPath := filepath.Join(tmp, "config.yaml")
	data := strings.Join([]string{
		"version: 1",
		"twitch_notifier:",
		"  channels:",
		"    - streamer1:",
		"        notify: true",
		"    - streamer2:",
		"    - streamer3: ''",
	}, "\n")
	if err := os.WriteFile(configPath, []byte(data), 0o644); err != nil {
		t.Fatalf("failed to write config: %v", err)
	}

	cfg, err := Load(configPath)
	if err != nil {
		t.Fatalf("Load() failed: %v", err)
	}

	want := []TwitchChannel{
		{Name: "streamer1", Notify: true},
		{Name: "streamer2"},
		{Name: "streamer3"},
	}
	if !slices.Equal(cfg.TwitchNotifier.Channels, want) {
		t.Fatalf("channels = %+v, want %+v", cfg.TwitchNotifier.Channels, want)
	}
}

func TestLoadRejectsMalformedTwitchChannels(t *testing.T) {
	tests := []struct {
		name  string
		entry string
		want  string
	}{
		{
			name:  "legacy scalar entry",
			entry: "    - streamer1",
			want:  "single channel-name entry",
		},
		{
			name:  "several channels in one entry",
			entry: "    - streamer1:\n      streamer2:",
			want:  "single channel-name entry",
		},
		{
			name:  "scalar options",
			entry: "    - streamer1: live",
			want:  "options must be a mapping or empty",
		},
	}

	for _, tc := range tests {
		t.Run(tc.name, func(t *testing.T) {
			configPath := filepath.Join(t.TempDir(), "config.yaml")
			data := "version: 1\ntwitch_notifier:\n  channels:\n" + tc.entry + "\n"
			if err := os.WriteFile(configPath, []byte(data), 0o644); err != nil {
				t.Fatalf("failed to write config: %v", err)
			}

			_, err := Load(configPath)
			if err == nil || !strings.Contains(err.Error(), tc.want) {
				t.Fatalf("Load() = %v, want substring %q", err, tc.want)
			}
		})
	}
}

func TestLoadParsesUpdatesConfig(t *testing.T) {
	tmp := t.TempDir()
	home := filepath.Join(tmp, "home")
	t.Setenv("HOME", home)
	if err := os.MkdirAll(home, 0o755); err != nil {
		t.Fatalf("failed to create fake HOME: %v", err)
	}

	configPath := filepath.Join(tmp, "config.yaml")
	data := strings.Join([]string{
		"version: 1",
		"updates:",
		"  enabled: true",
		"  items:",
		"    - name: kanata",
		"      source: github_release",
		"      repo: jtroo/kanata",
		"      install_cmd: echo install",
		"      change_check_path: ~/bin/kanata",
		"      post_install_cmd: systemctl --user restart kanata.service",
		"      follow_logs_cmd: journalctl --user -u kanata.service -f",
		"    - name: rclone",
		"      source: github_release",
		"      repo: rclone/rclone",
		"      policy: major",
		"      install_cmd: echo rclone",
	}, "\n")
	if err := os.WriteFile(configPath, []byte(data), 0o644); err != nil {
		t.Fatalf("failed to write config: %v", err)
	}

	cfg, err := Load(configPath)
	if err != nil {
		t.Fatalf("Load() failed: %v", err)
	}
	if !cfg.Updates.Enabled {
		t.Fatalf("updates header = %+v", cfg.Updates)
	}
	if len(cfg.Updates.Items) != 2 {
		t.Fatalf("expected 2 update items, got %d", len(cfg.Updates.Items))
	}
	if cfg.Updates.Items[0].Policy != UpdatePolicyAll {
		t.Fatalf("default policy = %q, want %q", cfg.Updates.Items[0].Policy, UpdatePolicyAll)
	}
	if want := filepath.Join(home, "bin", "kanata"); cfg.Updates.Items[0].ChangeCheckPath != want {
		t.Fatalf("change_check_path = %q, want %q", cfg.Updates.Items[0].ChangeCheckPath, want)
	}
	if cfg.Updates.Items[1].Policy != UpdatePolicyMajor {
		t.Fatalf("rclone policy = %q, want %q", cfg.Updates.Items[1].Policy, UpdatePolicyMajor)
	}
}

func TestValidateRejectsInvalidUpdatesConfig(t *testing.T) {
	tests := []struct {
		name   string
		config UpdatesConfig
		want   string
	}{
		{
			name:   "enabled without items",
			config: UpdatesConfig{Enabled: true},
			want:   "updates.enabled requires",
		},
		{
			name: "invalid repo format",
			config: UpdatesConfig{
				Items: []UpdateItem{{Name: "kanata", Source: UpdateSourceGitHubRelease, Repo: "kanata", InstallCmd: "echo ok"}},
			},
			want: "owner/repo",
		},
		{
			name: "missing package for pacman",
			config: UpdatesConfig{
				Items: []UpdateItem{{Name: "pipewire", Source: UpdateSourcePacman, InstallCmd: "yay -Syu"}},
			},
			want: "package must not be empty",
		},
		{
			name: "bad policy",
			config: UpdatesConfig{
				Items: []UpdateItem{{Name: "pipewire", Source: UpdateSourcePacman, Package: "pipewire", Policy: "patch", InstallCmd: "yay -Syu"}},
			},
			want: "updates.items[0].policy",
		},
		{
			name: "bad regex",
			config: UpdatesConfig{
				Items: []UpdateItem{{Name: "kanata", Source: UpdateSourceGitHubRelease, Repo: "jtroo/kanata", LocalRegex: "[", InstallCmd: "echo ok"}},
			},
			want: "local_regex",
		},
	}

	for _, tc := range tests {
		t.Run(tc.name, func(t *testing.T) {
			err := tc.config.Validate()
			if err == nil || !strings.Contains(err.Error(), tc.want) {
				t.Fatalf("Validate() = %v, want substring %q", err, tc.want)
			}
		})
	}
}

// Cloud change listeners are opt-in per remote and inherit the watcher-wide
// poll interval unless the remote overrides it.
func TestLoadChangeNotifySettings(t *testing.T) {
	tmp := t.TempDir()
	t.Setenv("HOME", filepath.Join(tmp, "home"))
	if err := os.MkdirAll(filepath.Join(tmp, "home"), 0o755); err != nil {
		t.Fatalf("failed to create fake HOME: %v", err)
	}

	configPath := filepath.Join(tmp, "config.yaml")
	data := strings.Join([]string{
		"version: 1",
		"rclone_watcher:",
		"  change_notify_poll_interval: 45s",
		"  remotes:",
		"    - path: ~/Dropbox/sync",
		"      remote: dropbox:sync/",
		"      change_notify: true",
		"    - path: ~/OneDrive",
		"      remote: \"onedrive:\"",
		"      change_notify: true",
		"      change_notify_poll_interval: 2m",
		"    - path: ~/Music",
		"      remote: example-remote:media/",
	}, "\n")
	if err := os.WriteFile(configPath, []byte(data), 0o644); err != nil {
		t.Fatalf("failed to write config: %v", err)
	}

	cfg, err := Load(configPath)
	if err != nil {
		t.Fatalf("Load() failed: %v", err)
	}
	if cfg.RcloneWatcher.ChangeNotifyPollInterval != 45*time.Second {
		t.Fatalf("expected watcher poll interval 45s, got %v", cfg.RcloneWatcher.ChangeNotifyPollInterval)
	}
	if len(cfg.RcloneWatcher.Remotes) != 3 {
		t.Fatalf("expected three remotes, got %d", len(cfg.RcloneWatcher.Remotes))
	}

	dropbox := cfg.RcloneWatcher.Remotes[0]
	if !dropbox.ChangeNotify {
		t.Fatal("expected dropbox change listener enabled")
	}
	if dropbox.ChangeNotifyPollInterval != 0 {
		t.Fatalf("expected dropbox to inherit the watcher interval, got %v", dropbox.ChangeNotifyPollInterval)
	}

	onedrive := cfg.RcloneWatcher.Remotes[1]
	if !onedrive.ChangeNotify {
		t.Fatal("expected onedrive change listener enabled")
	}
	if onedrive.ChangeNotifyPollInterval != 2*time.Minute {
		t.Fatalf("expected onedrive poll interval 2m, got %v", onedrive.ChangeNotifyPollInterval)
	}

	if cfg.RcloneWatcher.Remotes[2].ChangeNotify {
		t.Fatal("expected box change listener to stay disabled")
	}
}

// Aggressive polling triggers HTTP 429s on OneDrive/Box, so values below the
// floor are clamped instead of silently accepted.
func TestLoadClampsChangeNotifyPollIntervalToFloor(t *testing.T) {
	tmp := t.TempDir()
	t.Setenv("HOME", filepath.Join(tmp, "home"))
	if err := os.MkdirAll(filepath.Join(tmp, "home"), 0o755); err != nil {
		t.Fatalf("failed to create fake HOME: %v", err)
	}

	configPath := filepath.Join(tmp, "config.yaml")
	data := strings.Join([]string{
		"version: 1",
		"rclone_watcher:",
		"  change_notify_poll_interval: 2s",
		"  remotes:",
		"    - path: ~/sync",
		"      remote: example-remote:sync",
	}, "\n")
	if err := os.WriteFile(configPath, []byte(data), 0o644); err != nil {
		t.Fatalf("failed to write config: %v", err)
	}

	cfg, err := Load(configPath)
	if err != nil {
		t.Fatalf("Load() failed: %v", err)
	}
	if cfg.RcloneWatcher.ChangeNotifyPollInterval != rcloneconfig.MinChangeNotifyPollInterval {
		t.Fatalf("expected poll interval clamped to %v, got %v", rcloneconfig.MinChangeNotifyPollInterval, cfg.RcloneWatcher.ChangeNotifyPollInterval)
	}
}

func TestLoadRejectsRemoteChangeNotifyPollIntervalBelowFloor(t *testing.T) {
	tmp := t.TempDir()
	t.Setenv("HOME", filepath.Join(tmp, "home"))
	if err := os.MkdirAll(filepath.Join(tmp, "home"), 0o755); err != nil {
		t.Fatalf("failed to create fake HOME: %v", err)
	}

	configPath := filepath.Join(tmp, "config.yaml")
	data := strings.Join([]string{
		"version: 1",
		"rclone_watcher:",
		"  remotes:",
		"    - path: ~/OneDrive",
		"      remote: \"onedrive:\"",
		"      change_notify_poll_interval: 5s",
	}, "\n")
	if err := os.WriteFile(configPath, []byte(data), 0o644); err != nil {
		t.Fatalf("failed to write config: %v", err)
	}

	_, err := Load(configPath)
	if err == nil {
		t.Fatal("expected a per-remote poll interval below the floor to be rejected")
	}
	if !strings.Contains(err.Error(), "change_notify_poll_interval") {
		t.Fatalf("expected change_notify_poll_interval error, got %v", err)
	}
}

func TestLoadRejectsLegacyNumericDurationValues(t *testing.T) {
	tmp := t.TempDir()
	configPath := filepath.Join(tmp, "config.yaml")
	data := strings.Join([]string{
		"version: 1",
		"twitch_notifier:",
		"  polling_interval: 90",
		"rclone_watcher:",
		"  min_sync_delay: 25",
		"  debounce: 8",
		"  periodic_sync: 180",
		"  remotes:",
		"    - path: /tmp/sync",
		"      remote: example-remote:sync",
	}, "\n")
	if err := os.WriteFile(configPath, []byte(data), 0o644); err != nil {
		t.Fatalf("failed to write config: %v", err)
	}

	_, err := Load(configPath)
	if err == nil {
		t.Fatal("expected legacy numeric durations to fail parsing")
	}
	if !strings.Contains(err.Error(), "duration") {
		t.Fatalf("expected duration parsing error, got %v", err)
	}
}

// Durations must be positive; negative day values are the only case the
// standard library parser cannot reject on its own, so assert both suffixes.
func TestLoadRejectsInvalidDurationValues(t *testing.T) {
	for _, value := range []string{"-5m", "-1d"} {
		t.Run(value, func(t *testing.T) {
			tmp := t.TempDir()
			configPath := filepath.Join(tmp, "config.yaml")
			data := strings.Join([]string{
				"version: 1",
				"rclone_watcher:",
				"  debounce: " + value,
				"  remotes:",
				"    - path: /tmp/sync",
				"      remote: example-remote:sync",
			}, "\n")
			if err := os.WriteFile(configPath, []byte(data), 0o644); err != nil {
				t.Fatalf("failed to write config: %v", err)
			}

			_, err := Load(configPath)
			if err == nil {
				t.Fatalf("expected duration %q to fail parsing", value)
			}
			if !strings.Contains(err.Error(), "duration") {
				t.Fatalf("expected duration parsing error, got %v", err)
			}
		})
	}
}

func TestLoadIgnoresLegacyDurationKeyNames(t *testing.T) {
	tmp := t.TempDir()
	configPath := filepath.Join(tmp, "config.yaml")
	data := strings.Join([]string{
		"version: 1",
		"rclone_watcher:",
		"  debounce_seconds: 10s",
		"  remotes:",
		"    - path: /tmp/sync",
		"      remote: example-remote:sync",
	}, "\n")
	if err := os.WriteFile(configPath, []byte(data), 0o644); err != nil {
		t.Fatalf("failed to write config: %v", err)
	}

	cfg, err := Load(configPath)
	if err != nil {
		t.Fatalf("unknown legacy config keys must remain readable: %v", err)
	}
	defaultConfig := DefaultConfig()
	if cfg.RcloneWatcher.DebounceInterval != defaultConfig.RcloneWatcher.DebounceInterval {
		t.Fatalf("legacy debounce key changed the current setting: got %s, want %s",
			cfg.RcloneWatcher.DebounceInterval, defaultConfig.RcloneWatcher.DebounceInterval)
	}
}

func TestLoadAcceptsDayDurations(t *testing.T) {
	tmp := t.TempDir()
	configPath := filepath.Join(tmp, "config.yaml")
	data := strings.Join([]string{
		"version: 1",
		"twitch_notifier:",
		"  polling_interval: 1d",
		"rclone_watcher:",
		"  debounce: 10s",
		"  periodic_sync: 2d",
		"  remotes:",
		"    - path: /tmp/sync",
		"      remote: example-remote:sync",
	}, "\n")
	if err := os.WriteFile(configPath, []byte(data), 0o644); err != nil {
		t.Fatalf("failed to write config: %v", err)
	}

	cfg, err := Load(configPath)
	if err != nil {
		t.Fatalf("Load() failed: %v", err)
	}
	if cfg.TwitchNotifier.PollingInterval != 24*time.Hour {
		t.Fatalf("expected polling_interval 1d, got %v", cfg.TwitchNotifier.PollingInterval)
	}
	if cfg.RcloneWatcher.PeriodicSyncInterval != 48*time.Hour {
		t.Fatalf("expected periodic_sync 2d, got %v", cfg.RcloneWatcher.PeriodicSyncInterval)
	}
}

func TestLoadAcceptsUnknownFieldsForForwardCompatibility(t *testing.T) {
	tmp := t.TempDir()
	configPath := filepath.Join(tmp, "config.yaml")
	data := strings.Join([]string{
		"version: 1",
		"app:",
		"  status_dir: /tmp/status",
		"  unexpected_flag: true",
		"rclone_watcher:",
		"  remotes:",
		"    - path: /tmp/sync",
		"      remote: example-remote:sync",
		"twitch_notifier:",
		"  channels:",
		"    - example-channel:",
		"        notify: true",
		"        future_option: keep-reading",
	}, "\n")
	if err := os.WriteFile(configPath, []byte(data), 0o644); err != nil {
		t.Fatalf("failed to write config: %v", err)
	}

	if _, err := Load(configPath); err != nil {
		t.Fatalf("unknown synced fields should be ignored by this build: %v", err)
	}
}

func TestYamlDataRevisionTreatsInvalidMarkersAsNewer(t *testing.T) {
	cases := []struct {
		name string
		raw  string
		want uint64
	}{
		{name: "missing", raw: "", want: 0},
		{name: "legacy", raw: "data_revision: 0", want: 0},
		{name: "telegram-migration", raw: "data_revision: 1", want: 1},
		{name: "current", raw: "data_revision: 2", want: 2},
		{name: "future", raw: "data_revision: 3", want: 3},
		{name: "boolean", raw: "data_revision: true", want: ^uint64(0)},
		{name: "fractional", raw: "data_revision: 1.5", want: ^uint64(0)},
		{name: "negative", raw: "data_revision: -1", want: ^uint64(0)},
		{name: "string", raw: "data_revision: future", want: ^uint64(0)},
	}
	for _, test := range cases {
		t.Run(test.name, func(t *testing.T) {
			var document struct {
				DataRevision yaml.Node `yaml:"data_revision"`
			}
			if test.raw != "" {
				if err := yaml.Unmarshal([]byte(test.raw), &document); err != nil {
					t.Fatalf("failed to parse fixture: %v", err)
				}
			}
			if got := yamlDataRevision(document.DataRevision); got != test.want {
				t.Fatalf("yamlDataRevision() = %d, want %d", got, test.want)
			}
		})
	}
}

func TestLoadSetsDefaultMarkerFileWhenOmitted(t *testing.T) {
	tmp := t.TempDir()
	configPath := filepath.Join(tmp, "config.yaml")
	data := strings.Join([]string{
		"version: 1",
		"rclone_watcher:",
		"  remotes:",
		"    - path: /tmp/sync",
		"      remote: example-remote:sync",
	}, "\n")
	if err := os.WriteFile(configPath, []byte(data), 0o644); err != nil {
		t.Fatalf("failed to write config: %v", err)
	}

	cfg, err := Load(configPath)
	if err != nil {
		t.Fatalf("Load() failed: %v", err)
	}
	if len(cfg.RcloneWatcher.Remotes) != 1 {
		t.Fatalf("expected 1 remote, got %d", len(cfg.RcloneWatcher.Remotes))
	}
	marker := cfg.RcloneWatcher.Remotes[0].MarkerFile
	if marker == nil || *marker != rcloneconfig.DefaultMarkerFileName {
		t.Fatalf("expected default marker file %q, got %v", rcloneconfig.DefaultMarkerFileName, marker)
	}
}

func TestLoadRemoteOnExternalDisk(t *testing.T) {
	root := t.TempDir()
	t.Setenv("HOME", filepath.Join(root, "home"))
	local := filepath.Join(root, "mount", "external-drive", "remote-sync")
	backup := filepath.Join(root, "mount", "external-drive", "backup-data", "example-remote")
	configPath := filepath.Join(root, "config.yaml")
	data := "version: 1\nrclone_watcher:\n  remotes:\n    - path: " + local +
		"\n      remote: example-remote:sync/\n      backup_dir_local: " + backup + "\n"
	if err := os.WriteFile(configPath, []byte(data), 0o600); err != nil {
		t.Fatal(err)
	}
	cfg, err := Load(configPath)
	if err != nil {
		t.Fatal(err)
	}
	rc, err := InitRcloneConfig(cfg)
	if err != nil {
		t.Fatal(err)
	}
	remote := rc.RcloneWatcher.Remotes[0]
	if remote.LocalPath != local || remote.LocalBackupDir != backup || remote.RemotePath != "example-remote:sync/" {
		t.Fatalf("unexpected mounted remote: %+v", remote)
	}
	if _, err := os.Stat(filepath.Join(root, "mount")); !os.IsNotExist(err) {
		t.Fatalf("loading config touched the absent mount: %v", err)
	}
}

func TestLoadFloorsTooSmallWatcherIntervals(t *testing.T) {
	configPath := filepath.Join(t.TempDir(), "config.yaml")
	data := strings.Join([]string{
		"version: 1",
		"rclone_watcher:",
		"  min_sync_delay: 1s",
		"  debounce: 1s",
		"  periodic_sync: 5s",
		"  change_notify_poll_interval: 1s",
		"  remotes:",
		"    - path: /tmp/sync",
		"      remote: example-remote:sync",
	}, "\n")
	if err := os.WriteFile(configPath, []byte(data), 0o644); err != nil {
		t.Fatalf("failed to write config: %v", err)
	}

	cfg, err := Load(configPath)
	if err != nil {
		t.Fatalf("Load() error = %v", err)
	}

	if cfg.RcloneWatcher.MinSyncDelay != 10*time.Second {
		t.Fatalf("min_sync_delay = %v, want the 10s floor", cfg.RcloneWatcher.MinSyncDelay)
	}
	if cfg.RcloneWatcher.DebounceInterval != 5*time.Second {
		t.Fatalf("debounce = %v, want the 5s floor", cfg.RcloneWatcher.DebounceInterval)
	}
	if cfg.RcloneWatcher.PeriodicSyncInterval != time.Minute {
		t.Fatalf("periodic_sync = %v, want the 1m floor", cfg.RcloneWatcher.PeriodicSyncInterval)
	}
	if cfg.RcloneWatcher.ChangeNotifyPollInterval != rcloneconfig.MinChangeNotifyPollInterval {
		t.Fatalf("change_notify_poll_interval = %v, want the plugin floor", cfg.RcloneWatcher.ChangeNotifyPollInterval)
	}
}

func TestLoadFileHistoryConfiguration(t *testing.T) {
	tests := []struct {
		name      string
		settings  string
		wantOn    bool
		wantKeep  time.Duration
		wantError bool
	}{
		{name: "disabled by default", settings: "", wantOn: false, wantKeep: 7 * 24 * time.Hour},
		{name: "enabled with default retention", settings: "      file_history:\n        enabled: true\n", wantOn: true, wantKeep: 7 * 24 * time.Hour},
		{name: "custom retention", settings: "      file_history:\n        enabled: true\n        retention: 3d\n", wantOn: true, wantKeep: 3 * 24 * time.Hour},
		{name: "zero retention", settings: "      file_history:\n        enabled: true\n        retention: 0s\n", wantError: true},
		{name: "malformed retention", settings: "      file_history:\n        enabled: true\n        retention: never\n", wantError: true},
	}
	for _, test := range tests {
		t.Run(test.name, func(t *testing.T) {
			configPath := filepath.Join(t.TempDir(), "config.yaml")
			data := "version: 1\nrclone_watcher:\n  remotes:\n    - path: ~/Music\n      remote: example-remote:media/\n" + test.settings
			if err := os.WriteFile(configPath, []byte(data), 0o600); err != nil {
				t.Fatal(err)
			}
			cfg, err := Load(configPath)
			if test.wantError {
				if err == nil {
					t.Fatal("expected invalid retention to fail")
				}
				return
			}
			if err != nil {
				t.Fatalf("Load() error = %v", err)
			}
			pluginConfig, err := InitRcloneConfig(cfg)
			if err != nil {
				t.Fatalf("InitRcloneConfig() error = %v", err)
			}
			remote := pluginConfig.RcloneWatcher.Remotes[0]
			if remote.FileHistory.Enabled != test.wantOn || remote.FileHistory.Retention != test.wantKeep {
				t.Fatalf("FileHistory = %+v, want enabled=%v retention=%s", remote.FileHistory, test.wantOn, test.wantKeep)
			}
		})
	}
}

func TestFileHistoryDirectorySupportsHostOverride(t *testing.T) {
	var remote yamlRemote
	data := `path: ~/Music
remote: example-remote:media/
file_history:
  enabled: true
  directory: /srv/music-history
host_overrides:
  host-b:
    file_history:
      directory: /mount/external-drive/Music.history
`
	if err := yaml.Unmarshal([]byte(data), &remote); err != nil {
		t.Fatal(err)
	}
	for _, test := range []struct {
		host string
		want string
	}{
		{host: "host-b", want: "/mount/external-drive/Music.history"},
		{host: "host-a", want: "/srv/music-history"},
	} {
		t.Run(test.host, func(t *testing.T) {
			resolved := remote
			resolved.applyHostOverrides(test.host)
			watcherConfig := rcloneconfig.DefaultRcloneWatcherConfig()
			loadRcloneWatcher(&watcherConfig, yamlRcloneWatcherConfig{Remotes: []yamlRemote{resolved}}, test.host)
			if got := watcherConfig.Remotes[0].FileHistory.Directory; got != test.want {
				t.Fatalf("FileHistory.Directory = %q, want %q", got, test.want)
			}
		})
	}
}

func TestConfigCanEnableHistoryForBoxMusic(t *testing.T) {
	data := []byte(`rclone_watcher:
  remotes:
    - path: ~/Music
      remote: example-remote:media/
      file_history:
        enabled: true
        directory: ~/.local/state/mytoolbox/music-history
`)
	var parsed yamlConfig
	if err := yaml.Unmarshal(data, &parsed); err != nil {
		t.Fatal(err)
	}

	for _, remote := range parsed.RcloneWatcher.Remotes {
		if remote.Path == "~/Music" && remote.Remote == "example-remote:media/" && remote.FileHistory.Enabled {
			return
		}
	}

	t.Fatal("expected a configured music remote with file history enabled")
}

func TestLoadAndValidateGlobalNotificationsConfig(t *testing.T) {
	tmp := t.TempDir()
	validPath := filepath.Join(tmp, "valid.yaml")
	validData := strings.Join([]string{
		"version: 1",
		"global_notifications:",
		"  enabled: true",
		"  gist: '  abc123def456  '",
		"  file: '  notifications.txt  '",
	}, "\n")
	if err := os.WriteFile(validPath, []byte(validData), 0o644); err != nil {
		t.Fatal(err)
	}
	cfg, err := Load(validPath)
	if err != nil {
		t.Fatalf("Load() failed: %v", err)
	}
	if !cfg.GlobalNotifications.Enabled || cfg.GlobalNotifications.Gist != "abc123def456" || cfg.GlobalNotifications.File != "notifications.txt" {
		t.Fatalf("unexpected GlobalNotifications: %+v", cfg.GlobalNotifications)
	}

	invalidPath := filepath.Join(tmp, "invalid.yaml")
	invalidData := "version: 1\nglobal_notifications:\n  enabled: true\n  gist: '  '\n"
	if err := os.WriteFile(invalidPath, []byte(invalidData), 0o644); err != nil {
		t.Fatal(err)
	}
	if _, err := Load(invalidPath); err == nil || !strings.Contains(err.Error(), "global_notifications.gist") {
		t.Fatalf("expected global_notifications.gist validation error, got %v", err)
	}
}
