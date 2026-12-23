// Parses rclone configuration and remote settings.

package config

import (
	"strings"
	"time"

	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray"
	rcloneconfig "github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/config"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/watcher"
	"github.com/samber/lo"
)

// rcloneRemoteFromYAML converts one YAML remote into the watcher's contract.
func rcloneRemoteFromYAML(r yamlRemote) rcloneconfig.RcloneRemoteConfig {
	localPath := omnitray.ExpandPath(r.Path)
	excludePrefixes := lo.Map(r.WatcherExclude, func(p string, _ int) string {
		return watcher.NormalizeWatcherExcludePrefix(localPath, p)
	})

	markerFile := r.MarkerFile
	if markerFile == nil || strings.TrimSpace(*markerFile) == "" {
		defaultMarker := rcloneconfig.DefaultMarkerFileName
		markerFile = &defaultMarker
	}

	historyRetention := r.FileHistory.Retention.Duration
	if historyRetention <= 0 {
		historyRetention = 7 * 24 * time.Hour
	}
	historyDirectory := omnitray.ExpandPath(r.FileHistory.Directory)

	return rcloneconfig.RcloneRemoteConfig{
		FileHistory:            rcloneconfig.FileHistoryConfig{Enabled: r.FileHistory.Enabled, Retention: historyRetention, Directory: historyDirectory},
		LocalPath:              localPath,
		RemotePath:             r.Remote,
		URL:                    r.URL,
		LocalBackupDir:         omnitray.ExpandPath(r.BackupDirLocal),
		RemoteBackupDir:        r.BackupDirRemote,
		Hostnames:              r.Hostnames,
		ExtraArgs:              r.Args,
		WatcherExcludePaths:    r.WatcherExclude,
		WatcherExcludePrefixes: excludePrefixes,
		Overrides: rcloneconfig.RemoteOverrides{
			StorageAlertFreeMB:   r.StorageAlertFreeMB,
			PeriodicSyncInterval: durationOption(r.PeriodicSync),
			MinSyncDelay:         durationOption(r.MinSyncDelay),
		},
		MarkerFile:               markerFile,
		MaxWatchDepth:            r.MaxWatchDepth,
		ChangeNotify:             r.ChangeNotify != nil && *r.ChangeNotify,
		ChangeNotifyPollInterval: durationValue(r.ChangeNotifyPoll),
	}
}

// InitRcloneConfig builds the config the watcher and rclone plugin consume.
// Only fields mytoolbox owns are mapped; the plugin fills the rest from its
// defaults.
func InitRcloneConfig(cfg *AppConfig) (*rcloneconfig.AppConfig, error) {
	rcloneCfg := &rcloneconfig.AppConfig{
		StatusDir:     cfg.App.StatusDir,
		ConfigPath:    cfg.ConfigPath,
		RcloneWatcher: cfg.RcloneWatcher,
		Icons: rcloneconfig.IconConfig{
			IdleMenu:      cfg.Icons.IdleMenu,
			SyncingMenu:   cfg.Icons.SyncingMenu,
			SuccessMenu:   cfg.Icons.SuccessMenu,
			ErrorMenu:     cfg.Icons.ErrorMenu,
			ReconnectMenu: cfg.Icons.ReconnectMenu,
			PausedMenu:    cfg.Icons.PausedMenu,
		},
		CacheDirName: rcloneconfig.PluginDirName,
		DataDir:      rcloneconfig.DefaultAppConfig().DataDir,
		LogDir:       rcloneconfig.DefaultLogDir(),
		// Public-link records live in the synced dotfiles-sync checkout, so
		// another machine can unlink the same link.
		DotfilesRepoPath: cfg.DotfilesWatcher.RepoPath,
	}
	if err := rcloneCfg.Validate(); err != nil {
		return nil, err
	}
	return rcloneCfg, nil
}
