package config

import (
	"encoding/json"
	"os"
	"path/filepath"
	"testing"
	"time"

	"github.com/stretchr/testify/require"
)

func TestDefaultDirs(t *testing.T) {
	info, err := os.Stat(DefaultLogDir())
	require.NoError(t, err)
	require.True(t, info.IsDir())

	shmPath := DefaultShmPath("test-subpath")
	require.True(t, filepath.IsAbs(shmPath))
	info, err = os.Stat(filepath.Dir(shmPath))
	require.NoError(t, err)
	require.True(t, info.IsDir())
}

func TestRemoteMarkerPath(t *testing.T) {
	for root, want := range map[string]string{
		"onedrive:":                         "onedrive:.marker",
		"sftp:":                             "sftp:.marker",
		"sftp:/":                            "sftp:/.marker",
		"sftp:/srv/data/":                   "sftp:/srv/data/.marker",
		"example-remote:sync/":              "example-remote:sync/.marker",
		"example-remote:sync":               "example-remote:sync/.marker",
		"remote:folder:":                    "remote:folder:/.marker",
		":local:":                           ":local:.marker",
		"/":                                 "/.marker",
		"/mount/external-drive/remote-sync": "/mount/external-drive/remote-sync/.marker",
		"/mount/archive:":                   "/mount/archive:/.marker",
	} {
		require.Equal(t, want, RemoteMarkerPath(root, ".marker"))
	}
}

func TestGetPathID(t *testing.T) {
	home, _ := os.UserHomeDir()
	cases := []struct{ path, want string }{
		{"/tmp/somedir", "_tmp_somedir"},
		{filepath.Join(home, "Music"), "~_Music"},
		{filepath.Join(home, "Dropbox", "sync"), "~_Dropbox_sync"},
		{`C:\Users\me`, "C_Users_me"},
	}
	for _, test := range cases {
		require.Equal(t, test.want, GetPathID(test.path))
	}

	if home != "" {
		require.NotContains(t, GetPathID(home+"-sibling"), "~", "a home-prefix sibling must not collapse")
	}
}

func TestGetRcloneConfigPath(t *testing.T) {
	home, _ := os.UserHomeDir()
	cases := []struct{ localPath, wantBase string }{
		{filepath.Join(home, "remote-sync"), "~_remote-sync.conf"},
		{"/mount/external-drive/remote-sync", "_mount_external-drive_remote-sync.conf"},
		{filepath.Join(home, "PcloudSync"), "~_PcloudSync.conf"},
		{filepath.Join(home, "Dropbox", "sync"), "~_Dropbox_sync.conf"},
		{filepath.Join(home, "sync-root"), "~_sync-root.conf"},
	}
	expectedDir := filepath.Join(XDGConfigDir(), "rclone", "configs")
	if resolved, err := filepath.EvalSymlinks(expectedDir); err == nil {
		expectedDir = resolved
	}
	for _, test := range cases {
		path := GetRcloneConfigPath(test.localPath)
		require.Equal(t, test.wantBase, filepath.Base(path))
		require.Equal(t, expectedDir, filepath.Dir(path))
		require.Equal(t, ".conf", filepath.Ext(path))
	}
}

func TestGetRcloneConfigPathResolvesSymlink(t *testing.T) {
	tmp := t.TempDir()
	t.Setenv("XDG_CONFIG_HOME", tmp)

	targetDir := filepath.Join(tmp, "real-configs")
	require.NoError(t, os.MkdirAll(targetDir, 0o755))
	realConfig := filepath.Join(targetDir, "real_config.conf")
	require.NoError(t, os.WriteFile(realConfig, []byte("[remote]\ntype=mega\n"), 0o644))

	configsDir := filepath.Join(tmp, "rclone", "configs")
	require.NoError(t, os.MkdirAll(configsDir, 0o755))
	localPath := "/tmp/somedir"
	symlinkPath := filepath.Join(configsDir, GetPathID(localPath)+".conf")
	require.NoError(t, os.Symlink(realConfig, symlinkPath))

	require.Equal(t, realConfig, GetRcloneConfigPath(localPath))
}

func TestXDGDirs(t *testing.T) {
	t.Run("cache dir follows the env var", func(t *testing.T) {
		tmp := filepath.Join(os.TempDir(), "omnitray_test_cache")
		t.Setenv("XDG_CACHE_HOME", tmp)
		require.Equal(t, tmp, XDGCacheDir())
	})

	t.Run("cache dir ignores an empty env var", func(t *testing.T) {
		t.Setenv("XDG_CACHE_HOME", "")
		result := XDGCacheDir()
		require.True(t, filepath.IsAbs(result))
		require.Equal(t, ".cache", filepath.Base(result))
	})

	t.Run("config dir follows the env var", func(t *testing.T) {
		tmp := filepath.Join(os.TempDir(), "omnitray_test_config")
		t.Setenv("XDG_CONFIG_HOME", tmp)
		require.Equal(t, tmp, XDGConfigDir())
		require.Equal(t, filepath.Join(tmp, "rclone", "configs"), filepath.Dir(GetRcloneConfigPath("/tmp/myremote")))
	})

	t.Run("dolphin roots path lives in the cache dir", func(t *testing.T) {
		tmp := filepath.Join(os.TempDir(), "omnitray_test_cache2")
		t.Setenv("XDG_CACHE_HOME", tmp)
		require.Equal(t, filepath.Join(tmp, "omnitray-rclone-plugin", "dolphin_roots.json"), DolphinRootsPath())
	})
}

func TestBuildDolphinRoots(t *testing.T) {
	t.Run("dedupes excludes across the config", func(t *testing.T) {
		cfg := &AppConfig{
			StatusDir:  t.TempDir(),
			ConfigPath: "/tmp/mytoolbox/config.yaml",
			RcloneWatcher: RcloneWatcherConfig{
				CommonArgs: []string{"--exclude", "*.tmp", "--exclude", "*.bak"},
				Remotes: []RcloneRemoteConfig{
					{LocalPath: "/tmp/sync-a", RemotePath: "remote:a", ConfigIndex: 3, ExtraArgs: []string{"--exclude", "*.tmp", "--exclude", ".git/**"}},
					{LocalPath: "/tmp/sync-b", RemotePath: "remote:b"},
				},
			},
		}
		roots := BuildDolphinRoots(cfg)
		require.Len(t, roots.Roots, 2)
		require.Equal(t, cfg.ConfigPath, roots.ConfigPath)
		require.Equal(t, DolphinPendingStatePath(cfg.StatusDir), roots.PendingStatePath)
		require.Equal(t, []string{"*.tmp", "*.bak", ".git/**"}, roots.Roots[0].Excludes)
		require.Equal(t, 3, roots.Roots[0].ConfigIndex)
		require.Equal(t, []string{"*.tmp", "*.bak"}, roots.Roots[0].CommonExcludes)
		require.Equal(t, DolphinSnapshotPath("/tmp/sync-a"), roots.Roots[0].SnapshotPath)
		require.Empty(t, roots.Roots[0].Pending, "a plain config export carries no pending paths")
	})

	t.Run("includes only current-host roots", func(t *testing.T) {
		hostname, err := os.Hostname()
		require.NoError(t, err)
		cfg := &AppConfig{RcloneWatcher: RcloneWatcherConfig{Remotes: []RcloneRemoteConfig{
			{LocalPath: "/tmp/global", RemotePath: "remote:global"},
			{LocalPath: "/tmp/current", RemotePath: "remote:current", Hostnames: []string{hostname}},
			{LocalPath: "/tmp/other", RemotePath: "remote:other", Hostnames: []string{"other-host"}},
		}}}
		roots := BuildDolphinRoots(cfg)
		require.Len(t, roots.Roots, 2)
		require.Equal(t, "/tmp/global", roots.Roots[0].Path)
		require.Equal(t, "/tmp/current", roots.Roots[1].Path)
	})
}

func dolphinTestConfig(t *testing.T) *AppConfig {
	t.Helper()
	return &AppConfig{
		StatusDir: t.TempDir(),
		RcloneWatcher: RcloneWatcherConfig{
			Remotes: []RcloneRemoteConfig{{LocalPath: "/tmp/sync-a", RemotePath: "remote:a"}},
		},
	}
}

func TestBuildDolphinRootsWithState(t *testing.T) {
	cfg := dolphinTestConfig(t)
	roots := BuildDolphinRootsWithState(cfg,
		map[string][]string{"/tmp/sync-a": {"conflict.txt"}},
		map[string][]string{"/tmp/sync-a": {"docs", "docs/file.txt"}})
	require.Len(t, roots.Roots, 1)
	root := roots.Roots[0]
	require.Equal(t, []string{"docs", "docs/file.txt"}, root.Pending)
	require.Equal(t, []string{"conflict.txt"}, root.Conflicts)
	require.Equal(t, DolphinSnapshotPath("/tmp/sync-a"), root.SnapshotPath)
}

func TestDolphinRootsJSONCarriesConfigPathAndRemoteIndex(t *testing.T) {
	roots := BuildDolphinRoots(&AppConfig{
		ConfigPath: "/shared/dotfiles-sync/config.yaml",
		RcloneWatcher: RcloneWatcherConfig{Remotes: []RcloneRemoteConfig{{
			LocalPath: "/tmp/sync", RemotePath: "remote:sync/", ConfigIndex: 2,
			ConfigLocalPath: "~/Sync", ConfigRemotePath: "remote:sync/",
		}}},
	})
	data, err := json.Marshal(roots)
	require.NoError(t, err)
	var decoded DolphinRoots
	require.NoError(t, json.Unmarshal(data, &decoded))
	require.Equal(t, "/shared/dotfiles-sync/config.yaml", decoded.ConfigPath)
	require.Len(t, decoded.Roots, 1)
	require.Equal(t, 2, decoded.Roots[0].ConfigIndex)
	require.Equal(t, "~/Sync", decoded.Roots[0].ConfigLocalPath)
	require.Equal(t, "remote:sync/", decoded.Roots[0].ConfigRemotePath)
}

func TestExportDolphinRoots(t *testing.T) {
	readRoots := func(t *testing.T) DolphinRoots {
		t.Helper()
		data, err := os.ReadFile(DolphinRootsPath())
		require.NoError(t, err)
		var roots DolphinRoots
		require.NoError(t, json.Unmarshal(data, &roots))
		return roots
	}

	t.Run("writes pending and conflicting paths", func(t *testing.T) {
		t.Setenv("XDG_CACHE_HOME", t.TempDir())
		cfg := dolphinTestConfig(t)
		require.NoError(t, ExportDolphinRootsWithState(cfg,
			map[string][]string{"/tmp/sync-a": {"conflict.txt"}},
			map[string][]string{"/tmp/sync-a": {"docs", "docs/file.txt"}}))
		roots := readRoots(t)
		require.Len(t, roots.Roots, 1)
		require.Equal(t, DolphinPendingStatePath(cfg.StatusDir), roots.PendingStatePath)
		require.Equal(t, []string{"docs", "docs/file.txt"}, roots.Roots[0].Pending)
		require.Equal(t, []string{"conflict.txt"}, roots.Roots[0].Conflicts)
	})

	t.Run("drops cached pending paths", func(t *testing.T) {
		t.Setenv("XDG_CACHE_HOME", t.TempDir())
		cached := DolphinRoots{Roots: []DolphinRoot{{Path: "/tmp/sync-a", Pending: []string{"docs", "docs/file.txt"}}}}
		data, err := json.Marshal(cached)
		require.NoError(t, err)
		require.NoError(t, os.MkdirAll(filepath.Dir(DolphinRootsPath()), 0o755))
		require.NoError(t, os.WriteFile(DolphinRootsPath(), data, 0o644))

		require.NoError(t, ExportDolphinRoots(dolphinTestConfig(t)))
		require.Empty(t, readRoots(t).Roots[0].Pending)
	})

	t.Run("does not rewrite an unchanged file", func(t *testing.T) {
		t.Setenv("XDG_CACHE_HOME", t.TempDir())
		cfg := dolphinTestConfig(t)
		require.NoError(t, ExportDolphinRoots(cfg))
		first, err := os.Stat(DolphinRootsPath())
		require.NoError(t, err)
		require.NoError(t, ExportDolphinRoots(cfg))
		second, err := os.Stat(DolphinRootsPath())
		require.NoError(t, err)
		require.True(t, first.ModTime().Equal(second.ModTime()))
	})
}

func TestPathHelpers(t *testing.T) {
	for input, want := range map[string]string{
		"example-remote:sync/": "example-remote",
		"drive:":               "drive",
		"no-colon":             "no-colon",
	} {
		require.Equal(t, want, GetRootRemote(input))
	}

	home, _ := os.UserHomeDir()
	require.Equal(t, filepath.Join("Dropbox", "sync"), GetDisplayName(filepath.Join(home, "Dropbox", "sync")))

	excludes := ExtractExcludes([]string{"--exclude", "*.tmp", "--compare", "size,modtime", "--exclude", "*.bak", "--exclude=cache/**"})
	require.Equal(t, []string{"*.tmp", "*.bak", "cache/**"}, excludes)
}

func TestValidation(t *testing.T) {
	t.Run("defaults are valid", func(t *testing.T) {
		require.NoError(t, DefaultAppConfig().Validate())
		require.NoError(t, DefaultRcloneWatcherConfig().Validate())
	})

	t.Run("missing status dir", func(t *testing.T) {
		cfg := DefaultAppConfig()
		cfg.StatusDir = ""
		require.ErrorContains(t, cfg.Validate(), "status_dir must not be empty")
	})

	t.Run("duplicate remote paths", func(t *testing.T) {
		cfg := DefaultRcloneWatcherConfig()
		cfg.Remotes = []RcloneRemoteConfig{
			{LocalPath: "/tmp/music", RemotePath: "example-remote:music"},
			{LocalPath: "/tmp/music", RemotePath: "drive:music"},
		}
		require.ErrorContains(t, cfg.Validate(), `duplicates "/tmp/music"`)
	})

	t.Run("single local backup dir is accepted", func(t *testing.T) {
		remote := RcloneRemoteConfig{
			LocalPath: "/tmp/music", RemotePath: "example-remote:music", LocalBackupDir: "/tmp/music-backup",
		}
		require.NoError(t, remote.Validate())
	})
}

func TestHistoryRejectsRcloneFiltersThatCanReincludeItsDirectory(t *testing.T) {
	tests := []struct {
		name       string
		enabled    bool
		commonArgs []string
		extraArgs  []string
		wantError  string
	}{
		{name: "history disabled keeps include rules", extraArgs: []string{"--include", "*.mp3"}},
		{name: "exclude filters remain compatible", enabled: true, extraArgs: []string{"--exclude", "*.tmp"}},
		{name: "remote include assignment is rejected", enabled: true, extraArgs: []string{"--include=*.mp3"}, wantError: "--include"},
		{name: "common include-from is rejected", enabled: true, commonArgs: []string{"--include-from", "/tmp/include.txt"}, wantError: "--include-from"},
		{name: "filter files are rejected", enabled: true, extraArgs: []string{"--filter-from=/tmp/filter.txt"}, wantError: "--filter-from"},
		{name: "file lists are rejected", enabled: true, extraArgs: []string{"--files-from0", "-"}, wantError: "--files-from0"},
		{name: "delete-excluded is rejected", enabled: true, commonArgs: []string{"--delete-excluded"}, wantError: "--delete-excluded"},
	}
	for _, test := range tests {
		t.Run(test.name, func(t *testing.T) {
			cfg := DefaultRcloneWatcherConfig()
			cfg.CommonArgs = test.commonArgs
			cfg.Remotes = []RcloneRemoteConfig{{
				LocalPath:   "/tmp/music",
				RemotePath:  "example-remote:media/",
				ExtraArgs:   test.extraArgs,
				FileHistory: FileHistoryConfig{Enabled: test.enabled},
			}}
			err := cfg.Validate()
			if test.wantError == "" {
				require.NoError(t, err)
				return
			}
			require.ErrorContains(t, err, test.wantError)
		})
	}
}

func TestNormalizeClampsWatcherIntervals(t *testing.T) {
	cfg := RcloneWatcherConfig{
		MinSyncDelay:             time.Second,
		LockErrorThreshold:       1,
		DebounceInterval:         time.Second,
		PeriodicSyncInterval:     time.Second,
		ChangeNotifyPollInterval: time.Second,
	}
	cfg.Normalize()

	require.Equal(t, 10*time.Second, cfg.MinSyncDelay)
	require.Equal(t, 5*time.Second, cfg.DebounceInterval)
	require.Equal(t, time.Minute, cfg.PeriodicSyncInterval)
	require.Equal(t, MinChangeNotifyPollInterval, cfg.ChangeNotifyPollInterval)
	require.NoError(t, cfg.Validate(), "clamped intervals must satisfy the validator")
}

func TestEnabledOnHostFiltersByHostname(t *testing.T) {
	everywhere := RcloneRemoteConfig{}
	require.True(t, EnabledOnHost(&everywhere, "laptop"))

	scoped := RcloneRemoteConfig{Hostnames: []string{"laptop", "desktop"}}
	require.True(t, EnabledOnHost(&scoped, "desktop"))
	require.False(t, EnabledOnHost(&scoped, "server"))
}
