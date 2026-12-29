// Validates quick-action commands and configuration values.

package config

import (
	"fmt"
	"net/url"
	"os"
	"os/exec"
	"path/filepath"
	"regexp"
	"strings"
	"unicode"
)

// Validate checks the backup config's structural invariants.
func (c BackupConfig) Validate() error {
	if c.Enabled && len(c.Jobs) == 0 {
		return fmt.Errorf("backup.enabled requires at least one backup.jobs entry")
	}

	seen := make(map[string]struct{}, len(c.Jobs))
	for idx, job := range c.Jobs {
		prefix := fmt.Sprintf("backup.jobs[%d]", idx)
		name := strings.TrimSpace(job.Name)
		switch {
		case name == "":
			return fmt.Errorf("%s.name must not be empty", prefix)
		case strings.TrimSpace(job.Source) == "":
			return fmt.Errorf("%s.source must not be empty", prefix)
		case strings.TrimSpace(job.Destination) == "":
			return fmt.Errorf("%s.destination must not be empty", prefix)
		case filepath.Clean(job.Source) == filepath.Clean(job.Destination):
			return fmt.Errorf("%s.source and destination must differ", prefix)
		}
		if _, exists := seen[name]; exists {
			return fmt.Errorf("%s.name %q is duplicated", prefix, name)
		}
		seen[name] = struct{}{}

		seenHostnames := make(map[string]struct{}, len(job.Hostnames))
		for _, hostname := range job.Hostnames {
			trimmed := strings.TrimSpace(hostname)
			if trimmed == "" {
				return fmt.Errorf("%s.hostnames must not contain empty entries", prefix)
			}
			key := strings.ToLower(trimmed)
			if _, exists := seenHostnames[key]; exists {
				return fmt.Errorf("%s.hostnames contains %q more than once", prefix, trimmed)
			}
			seenHostnames[key] = struct{}{}
		}

		switch job.Strategy {
		case "", BackupStrategyJSONRootChecksum, BackupStrategySHA256:
		default:
			return fmt.Errorf(
				"%s.strategy %q must be one of %q or %q",
				prefix, job.Strategy, BackupStrategyJSONRootChecksum, BackupStrategySHA256,
			)
		}
		if job.Debounce < 0 {
			return fmt.Errorf("%s.debounce must not be negative", prefix)
		}
	}

	return c.validateDestinations()
}

// Validate checks the configured RSS feed URLs.
func (c RSSConfig) Validate() error {
	for idx, source := range c.Sources {
		prefix := fmt.Sprintf("rss.sources[%d]", idx)
		rawURL := strings.TrimSpace(source.URL)
		if rawURL == "" {
			return fmt.Errorf("%s.url must not be empty", prefix)
		}
		parsed, err := url.Parse(rawURL)
		if err != nil || parsed.Host == "" || (parsed.Scheme != "http" && parsed.Scheme != "https") {
			return fmt.Errorf("%s.url %q must be an http or https URL", prefix, source.URL)
		}
	}
	return nil
}

func (c GlobalNotificationsConfig) Validate() error {
	if c.Enabled && strings.TrimSpace(c.Gist) == "" {
		return fmt.Errorf("global_notifications.gist must not be empty when enabled")
	}
	return nil
}

// Validate checks the updates config's structural invariants.
func (c UpdatesConfig) Validate() error {
	if c.Enabled && len(c.Items) == 0 {
		return fmt.Errorf("updates.enabled requires at least one updates.items entry")
	}

	seen := make(map[string]struct{}, len(c.Items))
	for idx, item := range c.Items {
		prefix := fmt.Sprintf("updates.items[%d]", idx)
		name := strings.TrimSpace(item.Name)
		if name == "" {
			return fmt.Errorf("%s.name must not be empty", prefix)
		}
		if _, exists := seen[name]; exists {
			return fmt.Errorf("%s.name %q is duplicated", prefix, name)
		}
		seen[name] = struct{}{}

		switch item.Source {
		case UpdateSourceGitHubRelease:
			owner, repo, ok := strings.Cut(strings.TrimSpace(item.Repo), "/")
			if !ok || owner == "" || repo == "" || strings.Contains(repo, "/") {
				return fmt.Errorf("%s.repo %q must be in owner/repo format", prefix, item.Repo)
			}
		case UpdateSourcePacman, UpdateSourceAUR, UpdateSourcePyPI:
			if strings.TrimSpace(item.Package) == "" {
				return fmt.Errorf("%s.package must not be empty for source %q", prefix, item.Source)
			}
		case UpdateSourceCommand:
			if strings.TrimSpace(item.CheckCmd) == "" {
				return fmt.Errorf("%s.check_cmd must not be empty for source %q", prefix, item.Source)
			}
		default:
			return fmt.Errorf("%s.source %q is unsupported", prefix, item.Source)
		}

		switch item.Policy {
		case "", UpdatePolicyAll, UpdatePolicyMajor, UpdatePolicyCalVerYear:
		default:
			return fmt.Errorf("%s.policy %q must be one of %q, %q, or %q",
				prefix, item.Policy, UpdatePolicyAll, UpdatePolicyMajor, UpdatePolicyCalVerYear)
		}

		if item.LocalRegex != "" {
			if _, err := regexp.Compile(item.LocalRegex); err != nil {
				return fmt.Errorf("%s.local_regex: %w", prefix, err)
			}
		}

		if strings.TrimSpace(item.InstallCmd) == "" {
			return fmt.Errorf("%s.install_cmd must not be empty", prefix)
		}
		if strings.ContainsRune(item.InstallCmd, '\x00') {
			return fmt.Errorf("%s.install_cmd must not contain NUL bytes", prefix)
		}

		seenHostnames := make(map[string]struct{}, len(item.Hostnames))
		for _, hostname := range item.Hostnames {
			trimmed := strings.TrimSpace(hostname)
			if trimmed == "" {
				return fmt.Errorf("%s.hostnames must not contain empty entries", prefix)
			}
			key := strings.ToLower(trimmed)
			if _, exists := seenHostnames[key]; exists {
				return fmt.Errorf("%s.hostnames contains %q more than once", prefix, trimmed)
			}
			seenHostnames[key] = struct{}{}
		}
	}
	return nil
}

// validateDestinations ensures no two jobs write to the same file. Destinations
// are resolved per hostname, so a job shared by several machines must use the
// "{hostname}" placeholder instead of overwriting the others' backups.
func (c BackupConfig) validateDestinations() error {
	allHostnames := make([]string, 0, len(c.Jobs))
	seenHostnames := make(map[string]struct{}, len(c.Jobs))
	for _, job := range c.Jobs {
		for _, hostname := range job.hostnames() {
			key := strings.ToLower(hostname)
			if _, exists := seenHostnames[key]; exists {
				continue
			}
			seenHostnames[key] = struct{}{}
			allHostnames = append(allHostnames, hostname)
		}
	}

	owners := make(map[string]string, len(c.Jobs))
	for idx, job := range c.Jobs {
		resolved := make(map[string]string, len(job.Hostnames))
		for _, hostname := range job.expansionHostnames(allHostnames) {
			destination := job.resolvedDestination(hostname)
			if firstHostname, exists := resolved[destination]; exists {
				return fmt.Errorf(
					"backup.jobs[%d] (%q): destination %q is the same for hostnames %q and %q; add a %q placeholder to keep per-host backups apart",
					idx, job.Name, destination, firstHostname, hostname, BackupHostnamePlaceholder,
				)
			}
			resolved[destination] = hostname
			if owner, exists := owners[destination]; exists {
				return fmt.Errorf(
					"backup.jobs[%d] (%q): destination %q collides with backup job %q",
					idx, job.Name, destination, owner,
				)
			}
			owners[destination] = job.Name
		}
	}
	return nil
}

// Validate checks invariants after defaults and path expansion.
func (cfg *AppConfig) Validate() error {
	var problems []string

	if strings.TrimSpace(cfg.App.StatusDir) == "" {
		problems = append(problems, "app.status_dir must not be empty")
	}

	if cfg.TwitchNotifier.PollingInterval <= 0 {
		problems = append(problems, "twitch_notifier.polling_interval must be greater than 0")
	}

	if cfg.L4D2.PollingMinutes <= 0 {
		problems = append(problems, "l4d2.polling_minutes must be greater than 0")
	}

	if cfg.DotfilesWatcher.Enabled && strings.TrimSpace(cfg.DotfilesWatcher.RepoPath) == "" {
		problems = append(problems, "dotfiles_watcher.repo_path must not be empty when enabled")
	}

	if err := cfg.Backup.Validate(); err != nil {
		problems = append(problems, err.Error())
	}

	if err := cfg.Updates.Validate(); err != nil {
		problems = append(problems, err.Error())
	}

	if err := cfg.Telegram.Filter.Validate(); err != nil {
		problems = append(problems, err.Error())
	}
	if cfg.Telegram.Filter.Enabled {
		if strings.TrimSpace(cfg.Telegram.BotToken) == "" {
			problems = append(problems, "telegram.bot_token must not be empty when telegram.filter is enabled")
		}
		if strings.TrimSpace(cfg.Telegram.ChatID) == "" {
			problems = append(problems, "telegram.chat_id must not be empty when telegram.filter is enabled")
		}
	}

	if err := cfg.GlobalNotifications.Validate(); err != nil {
		problems = append(problems, err.Error())
	}

	if err := cfg.RSS.Validate(); err != nil {
		problems = append(problems, err.Error())
	}

	// One validator for the watcher block: it is the same contract the rclone
	// plugin consumes, so a duplicate path or short interval cannot pass here
	// and fail later at startup.
	if err := cfg.RcloneWatcher.Validate(); err != nil {
		problems = append(problems, err.Error())
	}

	for idx, action := range cfg.QuickActions {
		if strings.TrimSpace(action.Label) == "" {
			problems = append(problems, fmt.Sprintf("quick_actions[%d].label must not be empty", idx))
		}
		if err := ValidateQuickActionCommand(action.Command); err != nil {
			problems = append(problems, fmt.Sprintf("quick_actions[%d].command: %v", idx, err))
		}
	}

	if len(problems) > 0 {
		return fmt.Errorf("invalid mytoolbox config: %s", strings.Join(problems, "; "))
	}

	return nil
}

// ValidateQuickActionCommand rejects malformed commands before they reach a shell.
func ValidateQuickActionCommand(command string) error {
	trimmed := strings.TrimSpace(command)
	if trimmed == "" {
		return fmt.Errorf("must not be empty")
	}
	if strings.ContainsAny(trimmed, "\x00\r\n") {
		return fmt.Errorf("must not contain control newlines or NUL bytes")
	}
	if strings.ContainsAny(trimmed, "|&;()<>`") {
		return nil
	}
	first, ok := firstQuickActionToken(trimmed)
	if !ok {
		return fmt.Errorf("must include a command name")
	}
	if strings.ContainsRune(first, os.PathSeparator) || isShellBuiltin(first) {
		return nil
	}
	if _, err := exec.LookPath(first); err != nil {
		return fmt.Errorf("unknown command %q", first)
	}
	return nil
}

func firstQuickActionToken(command string) (string, bool) {
	for _, field := range strings.Fields(command) {
		if isShellEnvAssignment(field) {
			continue
		}
		return field, true
	}
	return "", false
}

func isShellEnvAssignment(token string) bool {
	idx := strings.IndexByte(token, '=')
	if idx <= 0 {
		return false
	}
	name := token[:idx]
	for i, r := range name {
		if r == '_' {
			continue
		}
		if unicode.IsLetter(r) {
			continue
		}
		if i > 0 && unicode.IsDigit(r) {
			continue
		}
		return false
	}
	return true
}

func isShellBuiltin(token string) bool {
	switch token {
	case ".", ":", "cd", "echo", "eval", "exec", "export", "printf", "pwd", "read", "source", "test", "true", "false":
		return true
	default:
		return false
	}
}
