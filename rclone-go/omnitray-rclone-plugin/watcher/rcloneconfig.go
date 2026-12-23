// Backs up and repairs rclone configuration files.

package watcher

import (
	"log/slog"
	"os"
	"path/filepath"

	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/config"
)

func GetRcloneConfigBackupDir() string {
	home, _ := os.UserHomeDir()
	return filepath.Join(home, ".config", "rclone", "backups")
}

func validateRcloneConfig(configPath string, expectedRemote *string) bool {
	data, err := os.ReadFile(configPath)
	if err != nil || len(data) == 0 {
		return false
	}

	sections := rcloneConfigSectionRE.FindAllStringSubmatch(string(data), -1)
	if len(sections) == 0 {
		return false
	}

	if expectedRemote != nil {
		for _, s := range sections {
			if s[1] == *expectedRemote {
				return true
			}
		}
		return false
	}
	return true
}

func backupKnownGoodConfig(configPath string) {
	if realPath, err := filepath.EvalSymlinks(configPath); err == nil {
		configPath = realPath
	}
	backupDir := GetRcloneConfigBackupDir()
	if err := os.MkdirAll(backupDir, 0o750); err != nil {
		slog.Warn("Failed to create rclone backup directory", "path", backupDir, "error", err)
		return
	}
	knownGood := filepath.Join(backupDir, filepath.Base(configPath)+".known-good")

	data, err := os.ReadFile(configPath)
	if err != nil {
		return
	}
	if err := omnitray.WriteFileAtomic(knownGood, data, 0o644); err != nil {
		slog.Warn("Failed to commit known-good rclone config", "dest", knownGood, "error", err)
	}
}

func restoreLastGoodConfig(configPath string, expectedRemote *string) {
	if realPath, err := filepath.EvalSymlinks(configPath); err == nil {
		configPath = realPath
	}
	confName := filepath.Base(configPath)
	knownGood := filepath.Join(GetRcloneConfigBackupDir(), confName+".known-good")

	if info, err := os.Stat(knownGood); err == nil && info.Size() > 0 && validateRcloneConfig(knownGood, expectedRemote) {
		data, readErr := os.ReadFile(knownGood)
		if readErr == nil {
			// One atomic step: removing the invalid config first would leave
			// the machine with no rclone config at all if the process died
			// between remove and rename.
			if writeErr := omnitray.WriteFileAtomic(configPath, data, 0o644); writeErr != nil {
				slog.Warn("Failed to restore known-good rclone config", "dest", configPath, "error", writeErr)
				return
			}
			slog.Info("Restored rclone config from known-good backup", "path", configPath)
			return
		}
	}
	slog.Warn("Could not restore a valid rclone config", "path", configPath)
}

func validateAndRepairConfigOnShutdown(cfg *config.AppConfig) {
	for i := range cfg.RcloneWatcher.Remotes {
		remote := &cfg.RcloneWatcher.Remotes[i]
		if !IsRemoteEnabled(remote) {
			continue
		}
		configPath := config.GetRcloneConfigPath(remote.LocalPath)
		if !fileExists(configPath) {
			continue
		}
		remoteName := config.GetRootRemote(remote.RemotePath)
		if !validateRcloneConfig(configPath, &remoteName) {
			slog.Warn("Rclone config is invalid on shutdown, restoring", "path", configPath)
			restoreLastGoodConfig(configPath, &remoteName)
		}
	}
}
