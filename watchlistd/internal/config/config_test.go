package config

import (
	"os"
	"path/filepath"
	"testing"

	"github.com/stretchr/testify/require"
)

func TestLoadOnlyWatchlistSettings(t *testing.T) {
	root := t.TempDir()
	t.Setenv("HOME", root)
	t.Setenv("XDG_CONFIG_HOME", root)
	path := filepath.Join(root, "mytoolbox", "config.yaml")
	require.NoError(t, os.MkdirAll(filepath.Dir(path), 0o755))
	require.NoError(t, os.WriteFile(path, []byte(`
rclone_watcher: does-not-have-to-be-valid
watchlist:
  lease_repo_path: ~/lease
dotfiles_watcher:
  enabled: false
  repo_path: ~/sync
twitch_notifier:
  client_id: test
  client_secret: fake
`), 0o600))

	settings, err := Load("")
	require.NoError(t, err)
	require.Equal(t, filepath.Join(root, "lease"), settings.Watchlist.LeaseRepoPath)
	require.Equal(t, filepath.Join(root, "sync"), settings.DotfilesWatcher.RepoPath)
	require.Equal(t, "test", settings.TwitchNotifier.ClientID)
	require.Equal(t, "fake", settings.TwitchNotifier.ClientSecret)
	require.Empty(t, settings.Watchlist.ContractRepoURL)
}

func TestLoadPrefersExistingDotfilesSyncConfig(t *testing.T) {
	root := t.TempDir()
	t.Setenv("HOME", root)
	t.Setenv("XDG_CONFIG_HOME", filepath.Join(root, "xdg"))
	syncRoot := filepath.Join(root, "dotfiles-sync")
	require.NoError(t, os.MkdirAll(syncRoot, 0o755))
	config := "watchlist:\n  lease_repo_path: ~/shared-leases\n"
	require.NoError(t, os.WriteFile(filepath.Join(syncRoot, "config.yaml"), []byte(config), 0o600))
	t.Setenv("DOTFILES_SYNC_REPO", syncRoot)

	settings, err := Load("")
	require.NoError(t, err)
	require.Equal(t, filepath.Join(root, "shared-leases"), settings.Watchlist.LeaseRepoPath)
}

func TestLoadReadsContractRepoURL(t *testing.T) {
	path := filepath.Join(t.TempDir(), "config.yaml")
	require.NoError(t, os.WriteFile(path, []byte(`watchlist:
  lease_repo_path: /tmp/lease
  contract_repo_url: https://api.github.com/repos/fork/dotfiles
`), 0o600))

	settings, err := Load(path)
	require.NoError(t, err)
	require.Equal(t, "https://api.github.com/repos/fork/dotfiles", settings.Watchlist.ContractRepoURL)
}

func TestInvalidContractRepoURLFails(t *testing.T) {
	path := filepath.Join(t.TempDir(), "config.yaml")
	require.NoError(t, os.WriteFile(path, []byte(`watchlist:
  lease_repo_path: /tmp/lease
  contract_repo_url: ftp://example.test/repo
`), 0o600))
	_, err := Load(path)
	require.ErrorContains(t, err, "watchlist.contract_repo_url")
}

func TestLoadDefaultsWhenConfigIsMissing(t *testing.T) {
	root := t.TempDir()
	t.Setenv("HOME", root)
	t.Setenv("XDG_CONFIG_HOME", root)
	configDir := filepath.Join(root, "mytoolbox")
	require.NoError(t, os.MkdirAll(configDir, 0o755))
	require.NoError(t, os.Symlink(filepath.Join(root, "missing-source.yaml"), filepath.Join(configDir, "config.yaml")))

	settings, err := Load("")
	require.NoError(t, err)
	require.Equal(t, filepath.Join(root, ".local/share/watchlistd/leases"), settings.Watchlist.LeaseRepoPath)
	require.Empty(t, settings.DotfilesWatcher.RepoPath)
	require.Empty(t, settings.TwitchNotifier.ClientID)
	require.Empty(t, settings.TwitchNotifier.ClientSecret)
	require.Empty(t, settings.Watchlist.ContractRepoURL)
}

func TestLoadKeepsReadAndParseErrors(t *testing.T) {
	directory := t.TempDir()
	_, err := Load(directory)
	require.ErrorContains(t, err, "read "+directory)

	path := filepath.Join(t.TempDir(), "malformed.yaml")
	require.NoError(t, os.WriteFile(path, []byte("watchlist: ["), 0o600))
	_, err = Load(path)
	require.ErrorContains(t, err, "parse "+path)
}

func TestEmptyLeasePathFails(t *testing.T) {
	path := filepath.Join(t.TempDir(), "config.yaml")
	require.NoError(t, os.WriteFile(path, []byte("watchlist:\n  lease_repo_path: '  '\n"), 0o600))
	_, err := Load(path)
	require.ErrorContains(t, err, "watchlist.lease_repo_path")
}
