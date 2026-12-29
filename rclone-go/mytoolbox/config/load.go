// Loads and migrates YAML configuration into typed settings.

package config

import (
	"bytes"
	"fmt"
	"log/slog"
	"os"
	"path/filepath"
	"sort"
	"strconv"
	"strings"
	"time"

	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray"
	rcloneconfig "github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/config"
	"gopkg.in/yaml.v3"
)

// yamlConfig is the top-level YAML parsing type.
type yamlConfig struct {
	DataRevision        yaml.Node                 `yaml:"data_revision"`
	Version             uint32                    `yaml:"version"`
	App                 AppSettings               `yaml:"app"`
	Icons               map[string]string         `yaml:"icons"`
	RcloneWatcher       yamlRcloneWatcherConfig   `yaml:"rclone_watcher"`
	TwitchNotifier      yamlTwitchNotifierConfig  `yaml:"twitch_notifier"`
	Telegram            yamlTelegramConfig        `yaml:"telegram"`
	TelegramFilter      yamlTelegramFilterConfig  `yaml:"telegram_filter"` // Legacy layout, migrated on load.
	Watchlist           yaml.Node                 `yaml:"watchlist"`       // Owned by watchlistd.
	DotfilesWatcher     DotfilesWatcherConfig     `yaml:"dotfiles_watcher"`
	L4D2                yamlL4D2Config            `yaml:"l4d2"`
	Backup              yamlBackupConfig          `yaml:"backup"`
	Updates             yamlUpdatesConfig         `yaml:"updates"`
	GlobalNotifications GlobalNotificationsConfig `yaml:"global_notifications"`
	HackerNews          yamlHackerNewsConfig      `yaml:"hackernews"`
	RSS                 yamlRSSConfig             `yaml:"rss"`
	QuickActions        []QuickAction             `yaml:"quick_actions"`
}

type yamlHackerNewsConfig struct {
	Enabled *bool `yaml:"enabled"`
}

type yamlRSSConfig struct {
	Enabled         *bool           `yaml:"enabled"`
	PollingInterval yamlDuration    `yaml:"polling_interval"`
	Sources         []yamlRSSSource `yaml:"sources"`
	ExcludeWords    []string        `yaml:"exclude_words"`
	HighlightWords  []string        `yaml:"highlight_words"`
}

// yamlRSSSource accepts either a plain feed URL string or a mapping with name
// and url so simple configurations stay short.
type yamlRSSSource struct {
	Name string `yaml:"name"`
	URL  string `yaml:"url"`
}

func (s *yamlRSSSource) UnmarshalYAML(value *yaml.Node) error {
	switch value.Kind {
	case yaml.ScalarNode:
		s.URL = strings.TrimSpace(value.Value)
		return nil
	case yaml.MappingNode:
		for i := 0; i+1 < len(value.Content); i += 2 {
			switch value.Content[i].Value {
			case "name":
				if err := value.Content[i+1].Decode(&s.Name); err != nil {
					return fmt.Errorf("rss source name: %w", err)
				}
			case "url":
				if err := value.Content[i+1].Decode(&s.URL); err != nil {
					return fmt.Errorf("rss source url: %w", err)
				}
			}
		}
		return nil
	default:
		return fmt.Errorf("rss source must be a URL string or a mapping with url")
	}
}

const currentConfigDataRevision uint64 = 2

func yamlDataRevision(node yaml.Node) uint64 {
	if node.Kind == 0 {
		return 0
	}
	if node.Kind != yaml.ScalarNode || node.Tag != "!!int" {
		return ^uint64(0)
	}
	revision, err := strconv.ParseUint(node.Value, 10, 64)
	if err != nil {
		return ^uint64(0)
	}
	return revision
}

type yamlUpdatesConfig struct {
	Enabled *bool            `yaml:"enabled"`
	Items   []yamlUpdateItem `yaml:"items"`
}

type yamlUpdateItem struct {
	Name              string   `yaml:"name"`
	Source            string   `yaml:"source"`
	Repo              string   `yaml:"repo"`
	Package           string   `yaml:"package"`
	IncludePrerelease bool     `yaml:"include_prerelease"`
	Policy            string   `yaml:"policy"`
	LocalCmd          string   `yaml:"local_cmd"`
	LocalRegex        string   `yaml:"local_regex"`
	LocalFile         string   `yaml:"local_file"`
	CheckCmd          string   `yaml:"check_cmd"`
	InstallCmd        string   `yaml:"install_cmd"`
	ChangeCheckPath   string   `yaml:"change_check_path"`
	PostInstallCmd    string   `yaml:"post_install_cmd"`
	FollowLogsCmd     string   `yaml:"follow_logs_cmd"`
	Hostnames         []string `yaml:"hostnames"`
}

type yamlL4D2Config struct {
	PollingMinutes *int `yaml:"polling_minutes"`
}

type yamlBackupConfig struct {
	Enabled *bool           `yaml:"enabled"`
	Jobs    []yamlBackupJob `yaml:"jobs"`
}

type yamlBackupJob struct {
	Name        string       `yaml:"name"`
	Source      string       `yaml:"source"`
	Destination string       `yaml:"destination"`
	Strategy    string       `yaml:"strategy"`
	Hostnames   []string     `yaml:"hostnames"`
	Debounce    yamlDuration `yaml:"debounce"`
}

type yamlRcloneWatcherConfig struct {
	Enabled                  *bool        `yaml:"enabled"`
	MinSyncDelay             yamlDuration `yaml:"min_sync_delay"`
	LockErrorThreshold       *uint32      `yaml:"lock_error_threshold"`
	Debounce                 yamlDuration `yaml:"debounce"`
	PeriodicSync             yamlDuration `yaml:"periodic_sync"`
	ChangeNotifyPollInterval yamlDuration `yaml:"change_notify_poll_interval"`
	CommonArgs               []string     `yaml:"common_args"`
	Remotes                  []yamlRemote `yaml:"remotes"`
	StorageAlertFreeMB       *uint64      `yaml:"storage_alert_free_mb"`
}

type yamlTwitchNotifierConfig struct {
	Enabled          *bool               `yaml:"enabled"`
	PollingInterval  yamlDuration        `yaml:"polling_interval"`
	ClientID         string              `yaml:"client_id"`
	ClientSecret     string              `yaml:"client_secret"`
	Channels         []yamlTwitchChannel `yaml:"channels"`
	TelegramBotToken string              `yaml:"telegram_bot_token"` // Legacy, migrated to telegram.bot_token.
	TelegramChatID   yamlFlexibleString  `yaml:"telegram_chat_id"`   // Legacy, migrated to telegram.chat_id.
}

type yamlTelegramConfig struct {
	BotToken *string                  `yaml:"bot_token"`
	ChatID   yamlFlexibleString       `yaml:"chat_id"`
	Filter   yamlTelegramFilterConfig `yaml:"filter"`
}

type yamlTelegramFilterConfig struct {
	Enabled         *bool        `yaml:"enabled"`
	PollingInterval yamlDuration `yaml:"polling_interval"`
	Channels        []string     `yaml:"channels"`
	Queries         [][]string   `yaml:"queries"`
}

// yamlTwitchChannel parses entries keyed by channel name, with an optional
// notify flag. A bare "name:" (or "name: ”") leaves notify false.
type yamlTwitchChannel struct {
	Name   string
	Notify bool
}

func (c *yamlTwitchChannel) UnmarshalYAML(value *yaml.Node) error {
	if value.Kind != yaml.MappingNode || len(value.Content) != 2 || value.Content[0].Kind != yaml.ScalarNode {
		return fmt.Errorf("twitch channel must be a single channel-name entry")
	}

	name := strings.TrimSpace(value.Content[0].Value)
	if name == "" {
		return fmt.Errorf("twitch channel name must not be empty")
	}
	c.Name = name

	options := value.Content[1]
	switch options.Kind {
	case yaml.ScalarNode:
		// A bare "channel:" or "channel: ''" means notify defaults to false.
		if options.Tag != "!!null" && strings.TrimSpace(options.Value) != "" {
			return fmt.Errorf("twitch channel %q options must be a mapping or empty", name)
		}
	case yaml.MappingNode:
		for i := 0; i+1 < len(options.Content); i += 2 {
			key := options.Content[i].Value
			if key == "notify" {
				if err := options.Content[i+1].Decode(&c.Notify); err != nil {
					return fmt.Errorf("twitch channel %q notify: %w", name, err)
				}
			}
		}
	default:
		return fmt.Errorf("twitch channel %q options must be a mapping or empty", name)
	}

	return nil
}

type yamlDuration struct {
	Duration time.Duration
	Set      bool
}

func (d *yamlDuration) UnmarshalText(text []byte) error {
	parsed, err := parseSimpleDuration(strings.TrimSpace(string(text)))
	if err != nil {
		return err
	}
	d.Duration = parsed
	return nil
}

func (d *yamlDuration) UnmarshalYAML(value *yaml.Node) error {
	d.Set = true
	if value.Tag != "!!str" {
		return fmt.Errorf("duration %q must be a string like 10s, 5m, 2h, or 7d", value.Value)
	}
	return d.UnmarshalText([]byte(value.Value))
}

func parseSimpleDuration(val string) (time.Duration, error) {
	trimmed := strings.TrimSpace(val)
	if trimmed == "" {
		return 0, fmt.Errorf("duration must not be empty")
	}
	if strings.HasSuffix(trimmed, "d") {
		days, err := strconv.ParseInt(strings.TrimSuffix(trimmed, "d"), 10, 64)
		if err != nil || days < 0 {
			return 0, fmt.Errorf("invalid day duration %q", val)
		}
		const maxDays = (1<<63 - 1) / int64(24*time.Hour)
		if days > maxDays {
			return 0, fmt.Errorf("duration %q is too large", val)
		}
		return time.Duration(days) * 24 * time.Hour, nil
	}
	d, err := time.ParseDuration(trimmed)
	if err != nil {
		return 0, fmt.Errorf("invalid duration %q: %w", val, err)
	}
	if d < 0 {
		return 0, fmt.Errorf("duration %q must not be negative", val)
	}
	return d, nil
}

type yamlFlexibleString struct {
	Value string
	Set   bool
}

func (s *yamlFlexibleString) UnmarshalYAML(value *yaml.Node) error {
	s.Set = true
	if err := value.Decode(&s.Value); err == nil {
		return nil
	}
	if signed, err := strconv.ParseInt(strings.TrimSpace(value.Value), 10, 64); err == nil {
		s.Value = strconv.FormatInt(signed, 10)
		return nil
	}
	if unsigned, err := strconv.ParseUint(strings.TrimSpace(value.Value), 10, 64); err == nil {
		s.Value = strconv.FormatUint(unsigned, 10)
		return nil
	}
	return fmt.Errorf("invalid string value %q", value.Value)
}

// yamlRemote is the YAML shape of a configured remote; host overrides are
// applied here before it becomes an RcloneRemoteConfig.
type yamlRemote struct {
	Path               string                         `yaml:"path"`
	Remote             string                         `yaml:"remote"`
	URL                string                         `yaml:"url"`
	BackupDirLocal     string                         `yaml:"backup_dir_local"`
	BackupDirRemote    string                         `yaml:"backup_dir_remote"`
	Hostnames          []string                       `yaml:"hostnames"`
	Args               []string                       `yaml:"args"`
	WatcherExclude     []string                       `yaml:"watcher_exclude"`
	StorageAlertFreeMB *uint64                        `yaml:"storage_alert_free_mb"`
	PeriodicSync       yamlDuration                   `yaml:"periodic_sync"`
	MinSyncDelay       yamlDuration                   `yaml:"min_sync_delay"`
	ChangeNotify       *bool                          `yaml:"change_notify"`
	ChangeNotifyPoll   yamlDuration                   `yaml:"change_notify_poll_interval"`
	MarkerFile         *string                        `yaml:"marker_file"`
	HostOverrides      map[string]*yamlRemoteOverride `yaml:"host_overrides"`
	MaxWatchDepth      *int                           `yaml:"max_depth"`
	FileHistory        yamlFileHistory                `yaml:"file_history"`
}

type yamlFileHistory struct {
	Enabled   bool         `yaml:"enabled"`
	Retention yamlDuration `yaml:"retention"`
	Directory string       `yaml:"directory"`
}

type yamlRemoteOverride struct {
	Path            string                   `yaml:"path"`
	Remote          string                   `yaml:"remote"`
	URL             string                   `yaml:"url"`
	BackupDirLocal  string                   `yaml:"backup_dir_local"`
	BackupDirRemote string                   `yaml:"backup_dir_remote"`
	Hostnames       []string                 `yaml:"hostnames"`
	Args            []string                 `yaml:"args"`
	FileHistory     *yamlFileHistoryOverride `yaml:"file_history"`
}

type yamlFileHistoryOverride struct {
	Directory *string `yaml:"directory"`
}

func (r *yamlRemote) applyOverride(ov *yamlRemoteOverride) {
	if ov == nil {
		return
	}
	if ov.Path != "" {
		r.Path = ov.Path
	}
	if ov.Remote != "" {
		r.Remote = ov.Remote
	}
	if ov.URL != "" {
		r.URL = ov.URL
	}
	if ov.BackupDirLocal != "" {
		r.BackupDirLocal = ov.BackupDirLocal
	}
	if ov.BackupDirRemote != "" {
		r.BackupDirRemote = ov.BackupDirRemote
	}
	if ov.Hostnames != nil {
		r.Hostnames = ov.Hostnames
	}
	if ov.Args != nil {
		r.Args = append(r.Args, ov.Args...)
	}
	if ov.FileHistory != nil && ov.FileHistory.Directory != nil {
		r.FileHistory.Directory = *ov.FileHistory.Directory
	}
}

func (r *yamlRemote) applyHostOverrides(hostname string) {
	if r.HostOverrides != nil {
		r.applyOverride(r.HostOverrides[hostname])
	}
}

func durationOption(value yamlDuration) *time.Duration {
	if !value.Set || value.Duration <= 0 {
		return nil
	}
	duration := value.Duration
	return &duration
}

func durationValue(value yamlDuration) time.Duration {
	if !value.Set || value.Duration <= 0 {
		return 0
	}
	return value.Duration
}

func applyDuration(target *time.Duration, value yamlDuration) {
	if value.Set && value.Duration > 0 {
		*target = value.Duration
	}
}

// Load reads the YAML config, applying defaults, overrides and validation.
func Load(path string) (*AppConfig, error) {
	if path == "" {
		path = DefaultConfigPath()
	}

	data, err := os.ReadFile(path)
	if err != nil {
		return nil, fmt.Errorf("config file not found at %s: %w", path, err)
	}
	resolvedPath, absErr := filepath.Abs(path)
	if absErr == nil {
		if realPath, evalErr := filepath.EvalSymlinks(resolvedPath); evalErr == nil {
			resolvedPath = realPath
		}
	}

	cfg := DefaultConfig()
	cfg.ConfigPath = resolvedPath

	// Seed parsing struct with defaults so yaml.v3 only overwrites present fields.
	parsed := yamlConfig{
		App:             cfg.App,
		DotfilesWatcher: cfg.DotfilesWatcher,
	}
	decoder := yaml.NewDecoder(bytes.NewReader(data))
	if err := decoder.Decode(&parsed); err != nil {
		return nil, fmt.Errorf("failed to parse config.yaml: %w", err)
	}
	if revision := yamlDataRevision(parsed.DataRevision); revision > currentConfigDataRevision {
		slog.Warn("configuration has a newer data revision; loading supported fields only",
			"data_revision", revision)
	}
	for index, remote := range parsed.RcloneWatcher.Remotes {
		if remote.FileHistory.Enabled && remote.FileHistory.Retention.Set && remote.FileHistory.Retention.Duration <= 0 {
			return nil, fmt.Errorf("rclone_watcher.remotes[%d].file_history.retention must be greater than 0", index)
		}
	}

	cfg.App.ConfigVersion = parsed.Version
	if parsed.App.StatusDir != "" {
		cfg.App.StatusDir = omnitray.ExpandPath(parsed.App.StatusDir)
	}
	cfg.App.DebugMode = parsed.App.DebugMode

	if parsed.Icons != nil {
		if err := setIconFields(&cfg.Icons, parsed.Icons); err != nil {
			return nil, err
		}
	}

	hostname, _ := os.Hostname()
	loadRcloneWatcher(&cfg.RcloneWatcher, parsed.RcloneWatcher, hostname)
	loadTwitchNotifier(&cfg.TwitchNotifier, parsed.TwitchNotifier)
	if err := loadTelegram(&cfg.Telegram, parsed.Telegram, parsed.TwitchNotifier, parsed.TelegramFilter); err != nil {
		return nil, err
	}

	cfg.DotfilesWatcher = parsed.DotfilesWatcher
	if cfg.DotfilesWatcher.RepoPath != "" {
		cfg.DotfilesWatcher.RepoPath = omnitray.ExpandPath(cfg.DotfilesWatcher.RepoPath)
	}
	if envRepo := strings.TrimSpace(os.Getenv("DOTFILES_SYNC_REPO")); envRepo != "" {
		expandedEnv := omnitray.ExpandPath(envRepo)
		if cfg.DotfilesWatcher.RepoPath != "" &&
			filepath.Clean(cfg.DotfilesWatcher.RepoPath) != filepath.Clean(expandedEnv) {
			slog.Warn("DOTFILES_SYNC_REPO differs from dotfiles_watcher.repo_path; using the environment repository",
				"env_repo", expandedEnv, "config_repo", cfg.DotfilesWatcher.RepoPath)
		}
		cfg.DotfilesWatcher.RepoPath = expandedEnv
	}

	if err := loadL4D2(&cfg.L4D2, parsed.L4D2); err != nil {
		return nil, err
	}
	loadBackup(&cfg.Backup, parsed.Backup)
	loadUpdates(&cfg.Updates, parsed.Updates)
	cfg.GlobalNotifications = GlobalNotificationsConfig{
		Enabled: parsed.GlobalNotifications.Enabled,
		Gist:    strings.TrimSpace(parsed.GlobalNotifications.Gist),
		File:    strings.TrimSpace(parsed.GlobalNotifications.File),
	}
	if parsed.HackerNews.Enabled != nil {
		cfg.HackerNews.Enabled = *parsed.HackerNews.Enabled
	}
	loadRSS(&cfg.RSS, parsed.RSS)
	cfg.QuickActions = parsed.QuickActions

	cfg.RcloneWatcher.Normalize()

	if err := cfg.Validate(); err != nil {
		return nil, err
	}

	slog.Debug("Configuration loaded", "path", path)
	return &cfg, nil
}

func loadRcloneWatcher(cfg *rcloneconfig.RcloneWatcherConfig, rw yamlRcloneWatcherConfig, hostname string) {
	if rw.Enabled != nil {
		cfg.Enabled = *rw.Enabled
	}
	applyDuration(&cfg.MinSyncDelay, rw.MinSyncDelay)
	applyDuration(&cfg.DebounceInterval, rw.Debounce)
	applyDuration(&cfg.PeriodicSyncInterval, rw.PeriodicSync)
	applyDuration(&cfg.ChangeNotifyPollInterval, rw.ChangeNotifyPollInterval)
	if rw.LockErrorThreshold != nil && *rw.LockErrorThreshold > 0 {
		cfg.LockErrorThreshold = *rw.LockErrorThreshold
	}
	if rw.CommonArgs != nil {
		cfg.CommonArgs = rw.CommonArgs
	}
	if rw.StorageAlertFreeMB != nil {
		cfg.StorageAlertFreeMB = *rw.StorageAlertFreeMB
	}

	for i := range rw.Remotes {
		remote := &rw.Remotes[i]
		configLocalPath := remote.Path
		configRemotePath := remote.Remote
		remote.applyHostOverrides(hostname)
		if remote.Path == "" {
			continue
		}
		loaded := rcloneRemoteFromYAML(*remote)
		loaded.ConfigIndex = i
		loaded.ConfigLocalPath = configLocalPath
		loaded.ConfigRemotePath = configRemotePath
		cfg.Remotes = append(cfg.Remotes, loaded)
	}
}

func loadTwitchNotifier(cfg *TwitchNotifierConfig, parsed yamlTwitchNotifierConfig) {
	if parsed.Enabled != nil {
		cfg.Enabled = *parsed.Enabled
	}
	if parsed.PollingInterval.Set {
		cfg.PollingInterval = parsed.PollingInterval.Duration
	}
	cfg.ClientID = parsed.ClientID
	cfg.ClientSecret = parsed.ClientSecret
	cfg.Channels = make([]TwitchChannel, 0, len(parsed.Channels))
	for _, channel := range parsed.Channels {
		cfg.Channels = append(cfg.Channels, TwitchChannel(channel))
	}
	if cfg.PollingInterval == 0 {
		cfg.PollingInterval = DefaultTwitchPollingInterval
	}
}

func loadTelegram(cfg *TelegramConfig, parsed yamlTelegramConfig, legacyTwitch yamlTwitchNotifierConfig, legacyFilter yamlTelegramFilterConfig) error {
	if parsed.BotToken != nil {
		cfg.BotToken = *parsed.BotToken
	} else {
		cfg.BotToken = legacyTwitch.TelegramBotToken
	}
	switch {
	case parsed.ChatID.Set:
		cfg.ChatID = parsed.ChatID.Value
	case legacyTwitch.TelegramChatID.Set:
		cfg.ChatID = legacyTwitch.TelegramChatID.Value
	}

	// Migrate the legacy top-level telegram_filter block field by field so a
	// partially migrated config keeps working.
	filter := parsed.Filter
	if filter.Enabled == nil {
		filter.Enabled = legacyFilter.Enabled
	}
	if !filter.PollingInterval.Set {
		filter.PollingInterval = legacyFilter.PollingInterval
	}
	if filter.Channels == nil {
		filter.Channels = legacyFilter.Channels
	}
	if filter.Queries == nil {
		filter.Queries = legacyFilter.Queries
	}
	return loadTelegramFilter(&cfg.Filter, filter)
}

func loadTelegramFilter(cfg *TelegramFilterConfig, parsed yamlTelegramFilterConfig) error {
	if parsed.Enabled != nil {
		cfg.Enabled = *parsed.Enabled
	}
	if parsed.PollingInterval.Set {
		cfg.PollingInterval = parsed.PollingInterval.Duration
	}

	cfg.Channels = make([]string, 0, len(parsed.Channels))
	for idx, raw := range parsed.Channels {
		channel, err := NormalizeTelegramChannel(raw)
		if err != nil {
			return fmt.Errorf("telegram.filter.channels[%d]: %w", idx, err)
		}
		cfg.Channels = append(cfg.Channels, channel)
	}

	cfg.Queries = make([][]string, 0, len(parsed.Queries))
	for _, query := range parsed.Queries {
		terms := make([]string, 0, len(query))
		for _, term := range query {
			terms = append(terms, strings.TrimSpace(term))
		}
		cfg.Queries = append(cfg.Queries, terms)
	}

	if cfg.PollingInterval == 0 {
		cfg.PollingInterval = DefaultTelegramFilterPollingInterval
	}
	return nil
}

func loadUpdates(cfg *UpdatesConfig, parsed yamlUpdatesConfig) {
	if parsed.Enabled != nil {
		cfg.Enabled = *parsed.Enabled
	}
	for _, item := range parsed.Items {
		loaded := UpdateItem{
			Name:              strings.TrimSpace(item.Name),
			Source:            UpdateSource(strings.TrimSpace(item.Source)),
			Repo:              strings.TrimSpace(item.Repo),
			Package:           strings.TrimSpace(item.Package),
			IncludePrerelease: item.IncludePrerelease,
			Policy:            UpdatePolicy(strings.TrimSpace(item.Policy)),
			LocalCmd:          strings.TrimSpace(item.LocalCmd),
			LocalRegex:        item.LocalRegex,
			LocalFile:         omnitray.ExpandPath(strings.TrimSpace(item.LocalFile)),
			CheckCmd:          strings.TrimSpace(item.CheckCmd),
			InstallCmd:        strings.TrimSpace(item.InstallCmd),
			ChangeCheckPath:   omnitray.ExpandPath(strings.TrimSpace(item.ChangeCheckPath)),
			PostInstallCmd:    strings.TrimSpace(item.PostInstallCmd),
			FollowLogsCmd:     strings.TrimSpace(item.FollowLogsCmd),
			Hostnames:         item.Hostnames,
		}
		if loaded.Policy == "" {
			loaded.Policy = UpdatePolicyAll
		}
		cfg.Items = append(cfg.Items, loaded)
	}
}

func loadRSS(cfg *RSSConfig, parsed yamlRSSConfig) {
	if parsed.Enabled != nil {
		cfg.Enabled = *parsed.Enabled
	}
	if parsed.PollingInterval.Set && parsed.PollingInterval.Duration > 0 {
		cfg.PollingInterval = parsed.PollingInterval.Duration
	}
	cfg.ExcludeWords = nonEmptyRSSWords(parsed.ExcludeWords)
	cfg.HighlightWords = normalizeRSSWords(parsed.HighlightWords)
	cfg.Sources = make([]RSSSource, 0, len(parsed.Sources))
	for _, source := range parsed.Sources {
		cfg.Sources = append(cfg.Sources, RSSSource{
			Name: strings.TrimSpace(source.Name),
			URL:  strings.TrimSpace(source.URL),
		})
	}
	if cfg.PollingInterval <= 0 {
		cfg.PollingInterval = DefaultRSSPollingInterval
	}
}

func normalizeRSSWords(words []string) []string {
	normalized := make([]string, 0, len(words))
	for _, word := range words {
		if word = strings.TrimSpace(word); word != "" {
			normalized = append(normalized, word)
		}
	}
	return normalized
}

func nonEmptyRSSWords(words []string) []string {
	nonEmpty := make([]string, 0, len(words))
	for _, word := range words {
		if word != "" {
			nonEmpty = append(nonEmpty, word)
		}
	}
	return nonEmpty
}

func loadL4D2(cfg *L4D2Config, parsed yamlL4D2Config) error {
	if parsed.PollingMinutes == nil {
		return nil
	}
	if *parsed.PollingMinutes < 0 {
		return fmt.Errorf("l4d2.polling_minutes must not be negative")
	}
	if *parsed.PollingMinutes > 0 {
		cfg.PollingMinutes = *parsed.PollingMinutes
	}
	return nil
}

func loadBackup(cfg *BackupConfig, parsed yamlBackupConfig) {
	if parsed.Enabled != nil {
		cfg.Enabled = *parsed.Enabled
	}
	for _, job := range parsed.Jobs {
		// "{hostname}" stays unresolved here: it expands per machine at job
		// start, and the collision check needs to see the placeholder.
		loaded := BackupJob{
			Name:        strings.TrimSpace(job.Name),
			Source:      omnitray.ExpandPath(strings.TrimSpace(job.Source)),
			Destination: omnitray.ExpandPath(strings.TrimSpace(job.Destination)),
			Strategy:    BackupStrategy(strings.TrimSpace(job.Strategy)),
			Hostnames:   job.Hostnames,
			Debounce:    job.Debounce.Duration,
		}
		if loaded.Strategy == "" {
			loaded.Strategy = BackupStrategySHA256
		}
		if loaded.Debounce <= 0 {
			loaded.Debounce = DefaultBackupDebounce
		}
		cfg.Jobs = append(cfg.Jobs, loaded)
	}
}

func setIconFields(icons *IconConfig, m map[string]string) error {
	fields := map[string]*string{
		"default":            &icons.Default,
		"syncing":            &icons.Syncing,
		"synced_ok":          &icons.SyncedOK,
		"fail":               &icons.Fail,
		"twitch":             &icons.Twitch,
		"paused":             &icons.Paused,
		"idle_menu":          &icons.IdleMenu,
		"syncing_menu":       &icons.SyncingMenu,
		"success_menu":       &icons.SuccessMenu,
		"error_menu":         &icons.ErrorMenu,
		"reconnect_menu":     &icons.ReconnectMenu,
		"logs_menu":          &icons.LogsMenu,
		"resync_menu":        &icons.ResyncMenu,
		"latest_files_menu":  &icons.LatestFilesMenu,
		"fix_lock_menu":      &icons.FixLockMenu,
		"paused_menu":        &icons.PausedMenu,
		"play_menu":          &icons.PlayMenu,
		"stop_menu":          &icons.StopMenu,
		"open_log_menu":      &icons.OpenLogMenu,
		"open_log_file_menu": &icons.OpenLogMenu,
	}
	unknown := make([]string, 0)
	for k, v := range m {
		if ptr, ok := fields[k]; ok {
			*ptr = v
			continue
		}
		unknown = append(unknown, k)
	}
	if len(unknown) > 0 {
		sort.Strings(unknown)
		return fmt.Errorf("invalid mytoolbox config: unknown icon keys: %s", strings.Join(unknown, ", "))
	}
	return nil
}
