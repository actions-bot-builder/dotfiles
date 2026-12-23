// Rclone plugin configuration types, defaults and parsing.

package config

import (
	"path/filepath"
	"slices"
	"time"
)

// PluginDirName is the subdirectory name under XDG config/cache/data/shm
// directories used by omnitray-rclone-plugin.
const PluginDirName = "omnitray-rclone-plugin"

// MinChangeNotifyPollInterval is the floor for change-notification polling.
// Aggressive polling triggers HTTP 429s on OneDrive/Box.
const MinChangeNotifyPollInterval = 30 * time.Second

type AppConfig struct {
	StatusDir string
	// ConfigPath is the host application's resolved YAML config file. It is
	// exported for companion tools that need to edit this same configuration.
	ConfigPath    string
	RcloneWatcher RcloneWatcherConfig
	Icons         IconConfig
	CacheDirName  string
	DataDir       string
	LogDir        string
	// DotfilesRepoPath is the dotfiles-sync checkout; its rclone-links
	// directory records public links so any machine can unlink them.
	DotfilesRepoPath string
}

// IconConfig holds freedesktop icon theme names (not file paths).
type IconConfig struct {
	IdleMenu      string
	SyncingMenu   string
	SuccessMenu   string
	ErrorMenu     string
	ReconnectMenu string
	PausedMenu    string
}

func DefaultIconConfig() IconConfig {
	return IconConfig{
		IdleMenu:      "emblem-pause-symbolic",
		SyncingMenu:   "emblem-synchronizing-symbolic",
		SuccessMenu:   "emblem-ok-symbolic",
		ErrorMenu:     "emblem-error-symbolic",
		ReconnectMenu: "network-wireless-acquiring-symbolic",
		PausedMenu:    "media-playback-pause-symbolic",
	}
}

func DefaultAppConfig() AppConfig {
	return AppConfig{
		StatusDir:     DefaultShmPath(filepath.Join(PluginDirName, "rclone-status")),
		RcloneWatcher: DefaultRcloneWatcherConfig(),
		Icons:         DefaultIconConfig(),
		CacheDirName:  PluginDirName,
		DataDir:       PluginDataDir(),
		LogDir:        DefaultLogDir(),
	}
}

type RcloneWatcherConfig struct {
	Enabled              bool
	MinSyncDelay         time.Duration
	LockErrorThreshold   uint32
	DebounceInterval     time.Duration
	PeriodicSyncInterval time.Duration
	// ChangeNotifyPollInterval is the default poll interval for remote change
	// notification workers; per-remote settings override it.
	ChangeNotifyPollInterval time.Duration
	CommonArgs               []string
	Remotes                  []RcloneRemoteConfig
	StorageAlertFreeMB       uint64
}

func DefaultRcloneWatcherConfig() RcloneWatcherConfig {
	return RcloneWatcherConfig{
		Enabled:                  true,
		MinSyncDelay:             20 * time.Second,
		LockErrorThreshold:       5,
		DebounceInterval:         10 * time.Second,
		PeriodicSyncInterval:     5 * time.Minute,
		ChangeNotifyPollInterval: MinChangeNotifyPollInterval,
		StorageAlertFreeMB:       500,
	}
}

// RemoteOverrides are per-remote replacements for watcher globals; nil means
// inherit the global.
type RemoteOverrides struct {
	StorageAlertFreeMB   *uint64
	PeriodicSyncInterval *time.Duration
	MinSyncDelay         *time.Duration
}

// RcloneRemoteConfig is one local↔remote bisync pair and its tweaks.
type RcloneRemoteConfig struct {
	FileHistory FileHistoryConfig
	// ConfigIndex is the remote's position in the host YAML remotes list.
	ConfigIndex int
	// ConfigLocalPath and ConfigRemotePath identify its unoverridden YAML entry.
	ConfigLocalPath        string
	ConfigRemotePath       string
	LocalPath              string
	RemotePath             string
	ExtraArgs              []string
	LocalBackupDir         string
	RemoteBackupDir        string
	URL                    string
	Hostnames              []string
	WatcherExcludePaths    []string
	WatcherExcludePrefixes []string
	Overrides              RemoteOverrides
	MarkerFile             *string
	MaxWatchDepth          *int
	// ChangeNotify enables a persistent rclone test changenotify listener.
	ChangeNotify bool
	// ChangeNotifyPollInterval overrides the watcher-wide interval for this
	// remote; zero inherits ChangeNotifyPollInterval from the watcher config.
	ChangeNotifyPollInterval time.Duration
}

// FileHistoryConfig controls local seven-day recovery for one synchronization root.
type FileHistoryConfig struct {
	Enabled   bool
	Retention time.Duration
	// Directory defaults to <root>/.history when empty.
	Directory string
}

// PeriodicInterval returns the cadence for this remote.
func (cfg RcloneRemoteConfig) PeriodicInterval(fallback time.Duration) time.Duration {
	if interval := cfg.Overrides.PeriodicSyncInterval; interval != nil && *interval > 0 {
		return *interval
	}
	return fallback
}

// EnabledOnHost reports whether a remote applies to hostname. An empty hostname
// list means every host runs it.
func EnabledOnHost(remote *RcloneRemoteConfig, hostname string) bool {
	return len(remote.Hostnames) == 0 || slices.Contains(remote.Hostnames, hostname)
}
