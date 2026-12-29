// Application configuration types and defaults for mytoolbox.

package config

import (
	"os"
	"path/filepath"
	"strings"
	"time"

	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray"
	rcloneconfig "github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/config"
)

const (
	appDirName = "mytoolbox"

	// DefaultTwitchPollingInterval is used when polling_interval is omitted or zero.
	DefaultTwitchPollingInterval = 2 * time.Minute

	// DefaultBackupDebounce is used when a backup job omits debounce.
	DefaultBackupDebounce = time.Second

	// DefaultTelegramFilterPollingInterval is used when polling_interval is omitted or zero.
	DefaultTelegramFilterPollingInterval = 2 * time.Minute

	// DefaultL4D2PollingMinutes is used when l4d2.polling_minutes is omitted or zero.
	DefaultL4D2PollingMinutes = 10

	// DefaultRSSPollingInterval is used when rss.polling_interval is omitted or zero.
	DefaultRSSPollingInterval = 15 * time.Minute
)

// BackupStrategy identifies how a backup job decides whether a source changed.
type BackupStrategy string

const (
	// BackupStrategyJSONRootChecksum compares the root "checksum" field of two
	// JSON docs — the format of Chrome's Bookmarks file.
	BackupStrategyJSONRootChecksum BackupStrategy = "json_root_checksum"
	// BackupStrategySHA256 compares file SHA-256 digests; the generic strategy.
	BackupStrategySHA256 BackupStrategy = "sha256"
)

// BackupHostnamePlaceholder is replaced with the local hostname in a job's
// source and destination, so one entry can serve several machines while keeping
// their backups in separate files.
const BackupHostnamePlaceholder = "{hostname}"

// AppConfig holds the complete application configuration loaded from YAML.
// UpdateSource identifies where an item checks for new releases.
type UpdateSource string

const (
	UpdateSourceGitHubRelease UpdateSource = "github_release"
	UpdateSourcePacman        UpdateSource = "pacman"
	UpdateSourceAUR           UpdateSource = "aur"
	UpdateSourcePyPI          UpdateSource = "pypi"
	UpdateSourceCommand       UpdateSource = "command"
)

// UpdatePolicy controls which version changes trigger update notifications.
type UpdatePolicy string

const (
	UpdatePolicyAll        UpdatePolicy = "all"
	UpdatePolicyMajor      UpdatePolicy = "major"
	UpdatePolicyCalVerYear UpdatePolicy = "calver_year"
)

type UpdatesConfig struct {
	Enabled bool         `yaml:"enabled"`
	Items   []UpdateItem `yaml:"items"`
}

type UpdateItem struct {
	Name              string       `yaml:"name"`
	Source            UpdateSource `yaml:"source"`
	Repo              string       `yaml:"repo"`
	Package           string       `yaml:"package"`
	IncludePrerelease bool         `yaml:"include_prerelease"`
	Policy            UpdatePolicy `yaml:"policy"`
	LocalCmd          string       `yaml:"local_cmd"`
	LocalRegex        string       `yaml:"local_regex"`
	LocalFile         string       `yaml:"local_file"`
	CheckCmd          string       `yaml:"check_cmd"`
	InstallCmd        string       `yaml:"install_cmd"`
	ChangeCheckPath   string       `yaml:"change_check_path"`
	PostInstallCmd    string       `yaml:"post_install_cmd"`
	FollowLogsCmd     string       `yaml:"follow_logs_cmd"`
	Hostnames         []string     `yaml:"hostnames"`
}

// AppliesTo reports whether the update check runs on hostname; empty means all.
func (u UpdateItem) AppliesTo(hostname string) bool {
	if len(u.Hostnames) == 0 {
		return true
	}
	hostname = strings.TrimSpace(hostname)
	for _, candidate := range u.Hostnames {
		if strings.EqualFold(strings.TrimSpace(candidate), hostname) {
			return true
		}
	}
	return false
}

type AppConfig struct {
	// ConfigPath is the resolved file MyToolbox loaded. Dolphin uses this exact
	// path when editing rclone_watcher exclusions.
	ConfigPath          string
	App                 AppSettings
	Icons               IconConfig
	RcloneWatcher       rcloneconfig.RcloneWatcherConfig
	TwitchNotifier      TwitchNotifierConfig
	Telegram            TelegramConfig
	DotfilesWatcher     DotfilesWatcherConfig
	L4D2                L4D2Config
	Backup              BackupConfig
	Updates             UpdatesConfig
	GlobalNotifications GlobalNotificationsConfig
	HackerNews          HackerNewsConfig
	RSS                 RSSConfig
	QuickActions        []QuickAction
}

// HackerNewsConfig holds the Hacker News plugin settings.
type HackerNewsConfig struct {
	Enabled bool `yaml:"enabled"`
}

// RSSConfig holds the generic RSS digest plugin settings.
type RSSConfig struct {
	Enabled         bool          `yaml:"enabled"`
	PollingInterval time.Duration `yaml:"-"`
	Sources         []RSSSource   `yaml:"sources"`
	ExcludeWords    []string      `yaml:"exclude_words"`
	HighlightWords  []string      `yaml:"highlight_words"`
}

// RSSSource is one configured RSS or Atom feed.
type RSSSource struct {
	Name string `yaml:"name"`
	URL  string `yaml:"url"`
}

// EffectivePollingInterval returns the configured interval or the default.
func (c RSSConfig) EffectivePollingInterval() time.Duration {
	if c.PollingInterval <= 0 {
		return DefaultRSSPollingInterval
	}
	return c.PollingInterval
}

type BackupConfig struct {
	Enabled bool        `yaml:"enabled"`
	Jobs    []BackupJob `yaml:"jobs"`
}

// BackupJob copies Source to Destination when the strategy says they differ;
// paths are "~"-expanded at config load. Hostnames restricts which machines run
// it (empty = all). "{hostname}" in paths expands per machine at job start,
// keeping several machines' backups apart in a synced destination directory.
type BackupJob struct {
	Name        string         `yaml:"name"`
	Source      string         `yaml:"source"`
	Destination string         `yaml:"destination"`
	Strategy    BackupStrategy `yaml:"strategy"`
	Hostnames   []string       `yaml:"hostnames"`
	Debounce    time.Duration  `yaml:"-"`
}

// AppliesTo reports whether the job runs on the host; no hostnames = every host.
func (j BackupJob) AppliesTo(hostname string) bool {
	if len(j.Hostnames) == 0 {
		return true
	}
	hostname = strings.TrimSpace(hostname)
	for _, candidate := range j.Hostnames {
		if strings.EqualFold(strings.TrimSpace(candidate), hostname) {
			return true
		}
	}
	return false
}

// ForHostname returns a copy with the hostname placeholder expanded in its paths.
func (j BackupJob) ForHostname(hostname string) BackupJob {
	j.Source = expandBackupHostname(j.Source, hostname)
	j.Destination = expandBackupHostname(j.Destination, hostname)
	return j
}

func expandBackupHostname(path, hostname string) string {
	if !strings.Contains(path, BackupHostnamePlaceholder) {
		return path
	}
	return strings.ReplaceAll(path, BackupHostnamePlaceholder, hostname)
}

func (j BackupJob) hostnames() []string {
	hostnames := make([]string, 0, len(j.Hostnames))
	for _, hostname := range j.Hostnames {
		if trimmed := strings.TrimSpace(hostname); trimmed != "" {
			hostnames = append(hostnames, trimmed)
		}
	}
	return hostnames
}

func (j BackupJob) resolvedDestination(hostname string) string {
	return filepath.Clean(expandBackupHostname(j.Destination, hostname))
}

// expansionHostnames lists the hostnames a destination must be resolved against
// for collision checks: the job's own, or — when it runs everywhere and uses the
// placeholder — every hostname in the config.
func (j BackupJob) expansionHostnames(allHostnames []string) []string {
	if hostnames := j.hostnames(); len(hostnames) > 0 {
		return hostnames
	}
	if len(allHostnames) > 0 && (strings.Contains(j.Source, BackupHostnamePlaceholder) ||
		strings.Contains(j.Destination, BackupHostnamePlaceholder)) {
		return allHostnames
	}
	// Nothing to expand: compare the unresolved placeholder as one destination.
	return []string{BackupHostnamePlaceholder}
}

type AppSettings struct {
	ConfigVersion uint32
	StatusDir     string `yaml:"status_dir"`
	DebugMode     bool   `yaml:"debug_mode"`
}

// IconConfig holds freedesktop icon theme names for the tray and menu items.
type IconConfig struct {
	Default         string
	Syncing         string
	SyncedOK        string
	Fail            string
	Twitch          string
	Paused          string
	IdleMenu        string
	SyncingMenu     string
	SuccessMenu     string
	ErrorMenu       string
	ReconnectMenu   string
	LogsMenu        string
	ResyncMenu      string
	LatestFilesMenu string
	FixLockMenu     string
	PausedMenu      string
	PlayMenu        string
	StopMenu        string
	OpenLogMenu     string
}

// TwitchChannel names a monitored streamer; Notify controls whether going
// live raises a desktop notification.
type TwitchChannel struct {
	Name   string
	Notify bool
}

type TwitchNotifierConfig struct {
	Enabled         bool            `yaml:"enabled"`
	PollingInterval time.Duration   `yaml:"polling_interval"`
	ClientID        string          `yaml:"client_id"`
	ClientSecret    string          `yaml:"client_secret"`
	Channels        []TwitchChannel `yaml:"channels"`
}

// TelegramConfig holds the bot credentials shared by Twitch notifications and
// the Telegram filter, plus the filter settings.
type TelegramConfig struct {
	BotToken string               `yaml:"bot_token"`
	ChatID   string               `yaml:"chat_id"`
	Filter   TelegramFilterConfig `yaml:"filter"`
}

// TelegramFilterConfig monitors public Telegram channel previews for
// keyword matches using the credentials in telegram.bot_token and
// telegram.chat_id.
type TelegramFilterConfig struct {
	Enabled         bool          `yaml:"enabled"`
	PollingInterval time.Duration `yaml:"polling_interval"`
	Channels        []string      `yaml:"channels"`
	Queries         [][]string    `yaml:"queries"`
}

type DotfilesWatcherConfig struct {
	Enabled  bool   `yaml:"enabled"`
	RepoPath string `yaml:"repo_path"`
}

// L4D2Config holds settings for the L4D2 server scraper plugin.
type L4D2Config struct {
	// PollingMinutes is the time between server refetches, always in minutes.
	PollingMinutes int `yaml:"polling_minutes"`
}

// PollingInterval returns the refetch interval, defaulting when unset.
func (c L4D2Config) PollingInterval() time.Duration {
	minutes := c.PollingMinutes
	if minutes <= 0 {
		minutes = DefaultL4D2PollingMinutes
	}
	return time.Duration(minutes) * time.Minute
}

type GlobalNotificationsConfig struct {
	Enabled bool   `yaml:"enabled"`
	Gist    string `yaml:"gist"`
	File    string `yaml:"file"`
}

// QuickAction is a user-defined command run from the tray menu.
type QuickAction struct {
	Label      string `yaml:"label"`
	Command    string `yaml:"command"`
	Background bool   `yaml:"background"`
}

func DefaultConfig() AppConfig {
	rcloneIcons := rcloneconfig.DefaultIconConfig()
	return AppConfig{
		App: AppSettings{
			StatusDir: rcloneconfig.DefaultAppConfig().StatusDir,
		},
		Icons: IconConfig{
			Default:         "cloudstatus",
			Syncing:         "emblem-synchronizing-symbolic",
			SyncedOK:        "cloudstatus",
			Fail:            "dialog-error",
			Twitch:          "mytoolbox-twitch",
			Paused:          "media-playback-pause",
			IdleMenu:        rcloneIcons.IdleMenu,
			SyncingMenu:     rcloneIcons.SyncingMenu,
			SuccessMenu:     rcloneIcons.SuccessMenu,
			ErrorMenu:       rcloneIcons.ErrorMenu,
			ReconnectMenu:   rcloneIcons.ReconnectMenu,
			LogsMenu:        "text-x-log-symbolic",
			ResyncMenu:      "view-refresh-symbolic",
			LatestFilesMenu: "document-open-recent-symbolic",
			FixLockMenu:     "document-decrypt-symbolic",
			PausedMenu:      rcloneIcons.PausedMenu,
			PlayMenu:        "media-playback-start-symbolic",
			StopMenu:        "media-playback-stop-symbolic",
			OpenLogMenu:     "text-x-log-symbolic",
		},
		RcloneWatcher: rcloneconfig.DefaultRcloneWatcherConfig(),
		TwitchNotifier: TwitchNotifierConfig{
			PollingInterval: DefaultTwitchPollingInterval,
		},
		Telegram: TelegramConfig{
			Filter: TelegramFilterConfig{
				PollingInterval: DefaultTelegramFilterPollingInterval,
			},
		},
		L4D2: L4D2Config{
			PollingMinutes: DefaultL4D2PollingMinutes,
		},
		HackerNews: HackerNewsConfig{
			Enabled: true,
		},
		RSS: RSSConfig{
			Enabled:         true,
			PollingInterval: DefaultRSSPollingInterval,
		},
	}
}

// AppConfigDir returns the platform-aware mytoolbox config directory.
func AppConfigDir() string {
	return filepath.Join(rcloneconfig.XDGConfigDir(), appDirName)
}

// AppCacheDir returns the platform-aware mytoolbox cache directory.
func AppCacheDir() string {
	return filepath.Join(rcloneconfig.XDGCacheDir(), appDirName)
}

// AppDataDir returns the platform-aware mytoolbox data directory.
func AppDataDir() string {
	return filepath.Join(rcloneconfig.XDGDataDir(), appDirName)
}

// AppRuntimePath returns a path for ephemeral runtime state.
func AppRuntimePath(name string) string {
	return rcloneconfig.DefaultShmPath(filepath.Join(appDirName, name))
}

// AppConfigPath returns a file path under the mytoolbox config directory.
func AppConfigPath(name string) string {
	return filepath.Join(AppConfigDir(), name)
}

// AppCachePath returns a file path under the mytoolbox cache directory.
func AppCachePath(name string) string {
	return filepath.Join(AppCacheDir(), name)
}

// DotfilesSyncConfigPath returns the config file path in the configured sync repo.
func DotfilesSyncConfigPath() string {
	repoPath := os.Getenv("DOTFILES_SYNC_REPO")
	if repoPath == "" {
		return ""
	}
	expanded := omnitray.ExpandPath(repoPath)
	return filepath.Join(expanded, "config.yaml")
}

// DefaultConfigPath returns the default config file path.
// Priority: 1) DOTFILES_SYNC_REPO env var, 2) ~/.config/mytoolbox/config.yaml
func DefaultConfigPath() string {
	if path := DotfilesSyncConfigPath(); path != "" {
		// Match the loader's behavior: use the synced config only if it can be
		// opened as a regular file, otherwise use the local fallback.
		if info, err := os.Stat(path); err == nil && info.Mode().IsRegular() {
			if file, openErr := os.Open(path); openErr == nil {
				_ = file.Close()
				return path
			}
		}
	}
	return AppConfigPath("config.yaml")
}
