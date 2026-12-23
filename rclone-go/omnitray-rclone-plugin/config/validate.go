// Validates rclone plugin configuration and history filters.

package config

import (
	"errors"
	"fmt"
	"strings"
	"time"
)

// Normalize clamps the watcher intervals to their minimums. Parsing uses it so
// a too-small YAML value degrades to the floor instead of refusing to start;
// Validate still rejects programmatic configs that skip this step.
func (cfg *RcloneWatcherConfig) Normalize() {
	if cfg.MinSyncDelay < 10*time.Second {
		cfg.MinSyncDelay = 10 * time.Second
	}
	if cfg.DebounceInterval < 5*time.Second {
		cfg.DebounceInterval = 5 * time.Second
	}
	if cfg.PeriodicSyncInterval < time.Minute {
		cfg.PeriodicSyncInterval = time.Minute
	}
	if cfg.ChangeNotifyPollInterval < MinChangeNotifyPollInterval {
		cfg.ChangeNotifyPollInterval = MinChangeNotifyPollInterval
	}
}

// Validate reports every config problem at once instead of failing on the first.
func (cfg AppConfig) Validate() error {
	var problems []string

	if strings.TrimSpace(cfg.StatusDir) == "" {
		problems = append(problems, "status_dir must not be empty")
	}
	if strings.TrimSpace(cfg.CacheDirName) == "" {
		problems = append(problems, "cache_dir_name must not be empty")
	}
	if strings.TrimSpace(cfg.DataDir) == "" {
		problems = append(problems, "data_dir must not be empty")
	}
	if strings.TrimSpace(cfg.LogDir) == "" {
		problems = append(problems, "log_dir must not be empty")
	}
	if err := cfg.RcloneWatcher.Validate(); err != nil {
		problems = append(problems, err.Error())
	}

	if len(problems) > 0 {
		return fmt.Errorf("invalid rclone app config: %s", strings.Join(problems, "; "))
	}
	return nil
}

func (cfg RcloneWatcherConfig) Validate() error {
	var problems []string

	if cfg.MinSyncDelay < 10*time.Second {
		problems = append(problems, "rclone_watcher.min_sync_delay must be at least 10s")
	}
	if cfg.LockErrorThreshold == 0 {
		problems = append(problems, "rclone_watcher.lock_error_threshold must be greater than 0")
	}
	if cfg.DebounceInterval < 5*time.Second {
		problems = append(problems, "rclone_watcher.debounce must be at least 5s")
	}
	if cfg.PeriodicSyncInterval < time.Minute {
		problems = append(problems, "rclone_watcher.periodic_sync must be at least 1m")
	}
	if cfg.ChangeNotifyPollInterval != 0 && cfg.ChangeNotifyPollInterval < MinChangeNotifyPollInterval {
		problems = append(problems, "rclone_watcher.change_notify_poll_interval must be at least 30s")
	}
	problems = append(problems, duplicateLocalPathProblems(cfg.Remotes)...)

	for idx, remote := range cfg.Remotes {
		if err := remote.Validate(); err != nil {
			problems = append(problems, fmt.Sprintf("rclone_watcher.remotes[%d]: %v", idx, err))
		}
		if remote.FileHistory.Enabled {
			for _, source := range []struct {
				name string
				args []string
			}{
				{name: "common_args", args: cfg.CommonArgs},
				{name: "args", args: remote.ExtraArgs},
			} {
				if flag := incompatibleHistoryFilterFlag(source.args); flag != "" {
					problems = append(problems, fmt.Sprintf(
						"rclone_watcher.remotes[%d].file_history cannot be combined with %s flag %s",
						idx, source.name, flag))
				}
			}
		}
	}

	if len(problems) > 0 {
		return errors.New(strings.Join(problems, "; "))
	}
	return nil
}

func incompatibleHistoryFilterFlag(args []string) string {
	incompatible := map[string]struct{}{
		"--include": {}, "--include-from": {},
		"--filter": {}, "-f": {}, "--filter-from": {},
		"--files-from": {}, "--files-from-raw": {}, "--files-from0": {},
		"--delete-excluded": {},
	}
	for _, arg := range args {
		flag, _, _ := strings.Cut(arg, "=")
		if _, ok := incompatible[flag]; ok {
			return flag
		}
	}
	return ""
}

func duplicateLocalPathProblems(remotes []RcloneRemoteConfig) []string {
	var problems []string
	seen := make(map[string]struct{}, len(remotes))
	for idx, remote := range remotes {
		if remote.LocalPath == "" {
			continue
		}
		if _, exists := seen[remote.LocalPath]; exists {
			problems = append(problems, fmt.Sprintf("rclone_watcher.remotes[%d].path duplicates %q", idx, remote.LocalPath))
			continue
		}
		seen[remote.LocalPath] = struct{}{}
	}
	return problems
}

func (cfg RcloneRemoteConfig) Validate() error {
	var problems []string

	if strings.TrimSpace(cfg.LocalPath) == "" {
		problems = append(problems, "path must not be empty")
	}
	if strings.TrimSpace(cfg.RemotePath) == "" {
		problems = append(problems, "remote must not be empty")
	}
	if cfg.MarkerFile != nil && strings.TrimSpace(*cfg.MarkerFile) == "" {
		problems = append(problems, "marker_file must not be empty when provided")
	}
	if cfg.ChangeNotifyPollInterval != 0 && cfg.ChangeNotifyPollInterval < MinChangeNotifyPollInterval {
		problems = append(problems, "change_notify_poll_interval must be at least 30s")
	}

	if len(problems) > 0 {
		return errors.New(strings.Join(problems, "; "))
	}
	return nil
}
