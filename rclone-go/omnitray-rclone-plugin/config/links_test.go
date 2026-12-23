package config

import (
	"os"
	"path/filepath"
	"testing"
	"time"

	"github.com/stretchr/testify/require"
)

func TestLinksDir(t *testing.T) {
	require.Empty(t, AppConfig{}.LinksDir())
	require.Empty(t, AppConfig{DotfilesRepoPath: "  "}.LinksDir())
	require.Equal(t, filepath.Join("/repo/shared-config", "rclone-links"),
		AppConfig{DotfilesRepoPath: "/repo/shared-config"}.LinksDir())
}

func TestLinkCapabilitiesForBackend(t *testing.T) {
	for backend, want := range map[string]LinkCapabilities{
		"box":        {Supported: true},
		"dropbox":    {Supported: true, Expire: true},
		"jottacloud": {Supported: true, Unlink: true},
		"mega":       {Supported: true},
		"onedrive":   {Supported: true, Expire: true},
		"pcloud":     {Supported: true},
		" Dropbox ":  {Supported: true, Expire: true}, //nolint:gocritic // surrounding whitespace is exactly what the lookup must tolerate
	} {
		got, ok := LinkCapabilitiesForBackend(backend)
		require.True(t, ok, backend)
		require.Equal(t, want, got, backend)
	}

	for _, backend := range []string{"", "crypt", "local", "unknown"} {
		_, ok := LinkCapabilitiesForBackend(backend)
		require.False(t, ok, backend)
	}
}

func TestRcloneBackendType(t *testing.T) {
	dir := t.TempDir()
	configPath := filepath.Join(dir, "remote.conf")
	content := `# global comment
[other]
type = pcloud

[dropbox]
; comment inside the section
type   =   dropbox  
token = secret

[broken]
type
`
	require.NoError(t, os.WriteFile(configPath, []byte(content), 0o644))

	require.Equal(t, "dropbox", RcloneBackendType(configPath, "dropbox"))
	require.Equal(t, "pcloud", RcloneBackendType(configPath, "other"))
	require.Empty(t, RcloneBackendType(configPath, "broken"))
	require.Empty(t, RcloneBackendType(configPath, "missing"))
	require.Empty(t, RcloneBackendType(filepath.Join(dir, "absent.conf"), "dropbox"))
	require.Empty(t, RcloneBackendType("", "dropbox"))
}

func TestBuildDolphinRootsExportsShareMetadata(t *testing.T) {
	t.Setenv("XDG_CONFIG_HOME", t.TempDir())

	localPath := t.TempDir()
	dotfilesRepo := t.TempDir()
	rcloneConfig := GetRcloneConfigPath(localPath)
	require.NoError(t, os.MkdirAll(filepath.Dir(rcloneConfig), 0o755))
	require.NoError(t, os.WriteFile(rcloneConfig, []byte("[dropbox]\ntype = dropbox\n"), 0o644))

	cfg := &AppConfig{
		StatusDir:        t.TempDir(),
		DotfilesRepoPath: dotfilesRepo,
		RcloneWatcher: RcloneWatcherConfig{Remotes: []RcloneRemoteConfig{{
			LocalPath:  localPath,
			RemotePath: "dropbox:sync/",
			URL:        "https://www.dropbox.com/home/sync/",
		}}},
	}

	roots := BuildDolphinRoots(cfg)
	require.Equal(t, filepath.Join(dotfilesRepo, "rclone-links"), roots.LinksDir)
	require.Len(t, roots.Roots, 1)

	root := roots.Roots[0]
	require.Equal(t, "dropbox", root.Remote)
	require.Equal(t, "dropbox:sync/", root.RemoteRoot)
	require.Equal(t, "dropbox", root.Backend)
	require.Equal(t, "https://www.dropbox.com/home/sync/", root.WebURL)
	require.Equal(t, rcloneConfig, root.RcloneConfig)
	require.NotNil(t, root.Link)
	require.Equal(t, LinkCapabilities{Supported: true, Expire: true}, *root.Link)
}

func TestBuildDolphinRootsSupportsUnlinkAndOmitsUnknownBackends(t *testing.T) {
	t.Setenv("XDG_CONFIG_HOME", t.TempDir())

	jottaPath := t.TempDir()
	jottaConfig := GetRcloneConfigPath(jottaPath)
	require.NoError(t, os.MkdirAll(filepath.Dir(jottaConfig), 0o755))
	require.NoError(t, os.WriteFile(jottaConfig, []byte("[jotta]\ntype = jottacloud\n"), 0o644))

	cryptPath := t.TempDir()
	cryptConfig := GetRcloneConfigPath(cryptPath)
	require.NoError(t, os.WriteFile(cryptConfig, []byte("[crypt]\ntype = crypt\n"), 0o644))

	cfg := &AppConfig{
		StatusDir: t.TempDir(),
		RcloneWatcher: RcloneWatcherConfig{Remotes: []RcloneRemoteConfig{
			{LocalPath: jottaPath, RemotePath: "jotta:sync/"},
			{LocalPath: cryptPath, RemotePath: "crypt:sync/"},
		}},
	}

	roots := BuildDolphinRoots(cfg)
	require.Empty(t, roots.LinksDir, "no dotfiles checkout means no link records")
	require.Len(t, roots.Roots, 2)
	require.NotNil(t, roots.Roots[0].Link)
	require.True(t, roots.Roots[0].Link.Supported)
	require.True(t, roots.Roots[0].Link.Unlink)
	require.False(t, roots.Roots[0].Link.Expire)
	require.Nil(t, roots.Roots[1].Link, "unsupported backends must not offer a share action")
}

func TestBuildDolphinRootsExportsConfiguredHistoryLocationAndExclusions(t *testing.T) {
	t.Setenv("XDG_CONFIG_HOME", t.TempDir())

	tests := []struct {
		name              string
		directory         func(root string) string
		wantDirectory     func(root string) string
		wantCustomExclude string
	}{
		{
			name:          "default history directory",
			directory:     func(string) string { return "" },
			wantDirectory: func(string) string { return ".history" },
		},
		{
			name:              "custom directory inside the sync root",
			directory:         func(root string) string { return filepath.Join(root, "Music.history") },
			wantDirectory:     func(string) string { return "Music.history" },
			wantCustomExclude: "/Music.history/**",
		},
		{
			name:          "custom directory outside the sync root",
			directory:     func(root string) string { return filepath.Join(filepath.Dir(root), "Music.history") },
			wantDirectory: func(root string) string { return filepath.Join(filepath.Dir(root), "Music.history") },
		},
	}

	for _, test := range tests {
		t.Run(test.name, func(t *testing.T) {
			rootPath := t.TempDir()
			remote := RcloneRemoteConfig{
				LocalPath:  rootPath,
				RemotePath: "example-remote:media/",
				FileHistory: FileHistoryConfig{
					Enabled:   true,
					Retention: 7 * 24 * time.Hour,
					Directory: test.directory(rootPath),
				},
			}

			roots := BuildDolphinRoots(&AppConfig{
				StatusDir:     t.TempDir(),
				RcloneWatcher: RcloneWatcherConfig{Remotes: []RcloneRemoteConfig{remote}},
			})
			require.Len(t, roots.Roots, 1)
			exported := roots.Roots[0]
			require.NotNil(t, exported.History)
			require.True(t, exported.History.Enabled)
			require.Equal(t, test.wantDirectory(rootPath), exported.History.Dir)
			require.Equal(t, int64(7*24*time.Hour), exported.History.RetentionNs)
			require.Equal(t, "nanoseconds", exported.History.TimestampUnit)
			require.Contains(t, exported.Excludes, "/.history/**")
			if test.wantCustomExclude != "" {
				require.Contains(t, exported.Excludes, test.wantCustomExclude)
			} else {
				require.NotContains(t, exported.Excludes, "/Music.history/**")
			}
		})
	}
}
