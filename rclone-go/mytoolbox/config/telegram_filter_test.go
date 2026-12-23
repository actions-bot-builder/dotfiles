package config

import (
	"os"
	"path/filepath"
	"slices"
	"strings"
	"testing"
	"time"
)

func TestLoadParsesTelegramFilterConfig(t *testing.T) {
	tmp := t.TempDir()
	home := filepath.Join(tmp, "home")
	t.Setenv("HOME", home)
	t.Setenv("XDG_CONFIG_HOME", filepath.Join(tmp, "xdg-config"))
	t.Setenv("XDG_CACHE_HOME", filepath.Join(tmp, "xdg-cache"))
	if err := os.MkdirAll(home, 0o755); err != nil {
		t.Fatalf("failed to create fake HOME: %v", err)
	}

	configPath := filepath.Join(tmp, "config.yaml")
	data := strings.Join([]string{
		"version: 1",
		"telegram:",
		"  bot_token: token",
		"  chat_id: 123",
		"  filter:",
		"    enabled: true",
		"    polling_interval: 45s",
		"    channels:",
		"      - https://t.me/samplechannel",
		"      - \"@samplechanneltwo\"",
		"      - t.me/ExampleChannel/123",
		"    queries:",
		"      - [\"Sample Game\"]",
		"      - [wireless, \" headphones \"]",
	}, "\n")
	if err := os.WriteFile(configPath, []byte(data), 0o644); err != nil {
		t.Fatalf("failed to write config: %v", err)
	}

	cfg, err := Load(configPath)
	if err != nil {
		t.Fatalf("Load() failed: %v", err)
	}
	if cfg.Telegram.BotToken != "token" || cfg.Telegram.ChatID != "123" {
		t.Fatalf("telegram credentials = (%q, %q)", cfg.Telegram.BotToken, cfg.Telegram.ChatID)
	}
	filter := cfg.Telegram.Filter
	if !filter.Enabled {
		t.Fatal("expected telegram.filter enabled")
	}
	if filter.PollingInterval != 45*time.Second {
		t.Fatalf("polling interval = %v", filter.PollingInterval)
	}
	if want := []string{"samplechannel", "samplechanneltwo", "examplechannel"}; !slices.Equal(filter.Channels, want) {
		t.Fatalf("channels = %v, want %v", filter.Channels, want)
	}
	if len(filter.Queries) != 2 || len(filter.Queries[1]) != 2 || filter.Queries[1][1] != "headphones" {
		t.Fatalf("queries = %v", filter.Queries)
	}
}

func loadTelegramTestConfig(t *testing.T, data string) *AppConfig {
	t.Helper()
	tmp := t.TempDir()
	home := filepath.Join(tmp, "home")
	t.Setenv("HOME", home)
	t.Setenv("XDG_CONFIG_HOME", filepath.Join(tmp, "xdg-config"))
	t.Setenv("XDG_CACHE_HOME", filepath.Join(tmp, "xdg-cache"))
	t.Setenv("DOTFILES_SYNC_REPO", "")
	if err := os.MkdirAll(home, 0o755); err != nil {
		t.Fatalf("failed to create fake HOME: %v", err)
	}
	configPath := filepath.Join(tmp, "config.yaml")
	if err := os.WriteFile(configPath, []byte(data), 0o644); err != nil {
		t.Fatalf("failed to write config: %v", err)
	}
	cfg, err := Load(configPath)
	if err != nil {
		t.Fatalf("Load() failed: %v", err)
	}
	return cfg
}

func TestLoadMigratesLegacyTelegramConfig(t *testing.T) {
	legacyYAML := func(revision string) string {
		lines := make([]string, 0, 16)
		if revision != "" {
			lines = append(lines, "data_revision: "+revision)
		}
		lines = append(lines,
			"version: 1",
			"twitch_notifier:",
			"  telegram_bot_token: legacy-token",
			"  telegram_chat_id: -5097204133",
			"telegram_filter:",
			"  enabled: true",
			"  polling_interval: 30s",
			"  channels:",
			"    - SampleChannel",
			"  queries:",
			"    - [\"airpods\", \"xm6\"]",
		)
		return strings.Join(lines, "\n")
	}

	for _, revision := range []string{"", "0", "1"} {
		name := revision
		if name == "" {
			name = "unversioned"
		}
		t.Run("revision-"+name, func(t *testing.T) {
			cfg := loadTelegramTestConfig(t, legacyYAML(revision))
			if cfg.Telegram.BotToken != "legacy-token" || cfg.Telegram.ChatID != "-5097204133" {
				t.Fatalf("telegram credentials = (%q, %q)", cfg.Telegram.BotToken, cfg.Telegram.ChatID)
			}
			filter := cfg.Telegram.Filter
			if !filter.Enabled || filter.PollingInterval != 30*time.Second {
				t.Fatalf("filter = %+v", filter)
			}
			if want := []string{"samplechannel"}; !slices.Equal(filter.Channels, want) {
				t.Fatalf("channels = %v, want %v", filter.Channels, want)
			}
			if len(filter.Queries) != 1 || !slices.Equal(filter.Queries[0], []string{"airpods", "xm6"}) {
				t.Fatalf("queries = %v", filter.Queries)
			}
		})
	}
}

func TestLoadTelegramPrefersNewRootOverLegacyLayout(t *testing.T) {
	data := strings.Join([]string{
		"data_revision: 2",
		"version: 1",
		"twitch_notifier:",
		"  telegram_bot_token: legacy-token",
		"  telegram_chat_id: \"111\"",
		"telegram_filter:",
		"  enabled: true",
		"  polling_interval: 30s",
		"  channels: [legacychannel]",
		"  queries: [[legacy]]",
		"telegram:",
		"  bot_token: new-token",
		"  chat_id: \"-222\"",
		"  filter:",
		"    enabled: false",
		"    polling_interval: 45s",
		"    channels: [newchannel]",
		"    queries: [[new]]",
	}, "\n")
	cfg := loadTelegramTestConfig(t, data)
	if cfg.Telegram.BotToken != "new-token" || cfg.Telegram.ChatID != "-222" {
		t.Fatalf("telegram credentials = (%q, %q)", cfg.Telegram.BotToken, cfg.Telegram.ChatID)
	}
	filter := cfg.Telegram.Filter
	if filter.Enabled || filter.PollingInterval != 45*time.Second {
		t.Fatalf("filter = %+v", filter)
	}
	if want := []string{"newchannel"}; !slices.Equal(filter.Channels, want) {
		t.Fatalf("channels = %v, want %v", filter.Channels, want)
	}
	if len(filter.Queries) != 1 || !slices.Equal(filter.Queries[0], []string{"new"}) {
		t.Fatalf("queries = %v", filter.Queries)
	}
}

func TestLoadTelegramAcceptsNewerDataRevision(t *testing.T) {
	data := strings.Join([]string{
		"data_revision: 999",
		"version: 1",
		"telegram:",
		"  bot_token: future-token",
		"  chat_id: \"-333\"",
		"  filter:",
		"    enabled: false",
	}, "\n")
	cfg := loadTelegramTestConfig(t, data)
	if cfg.Telegram.BotToken != "future-token" || cfg.Telegram.ChatID != "-333" {
		t.Fatalf("telegram credentials = (%q, %q)", cfg.Telegram.BotToken, cfg.Telegram.ChatID)
	}
	if cfg.Telegram.Filter.PollingInterval != DefaultTelegramFilterPollingInterval {
		t.Fatalf("polling interval = %v", cfg.Telegram.Filter.PollingInterval)
	}
}

func TestValidateRejectsInvalidTelegramFilterConfig(t *testing.T) {
	base := func() AppConfig {
		cfg := DefaultConfig()
		cfg.Telegram.BotToken = "token"
		cfg.Telegram.ChatID = "123"
		cfg.Telegram.Filter = TelegramFilterConfig{
			Enabled:         true,
			PollingInterval: time.Minute,
			Channels:        []string{"samplechannel"},
			Queries:         [][]string{{"Sample Game"}},
		}
		return cfg
	}

	tests := []struct {
		name   string
		change func(*AppConfig)
		want   string
	}{
		{
			name:   "missing channels",
			change: func(cfg *AppConfig) { cfg.Telegram.Filter.Channels = nil },
			want:   "telegram.filter.channels",
		},
		{
			name:   "missing queries",
			change: func(cfg *AppConfig) { cfg.Telegram.Filter.Queries = nil },
			want:   "telegram.filter.queries",
		},
		{
			name: "empty query term",
			change: func(cfg *AppConfig) {
				cfg.Telegram.Filter.Queries = [][]string{{"wireless", " "}}
			},
			want: "telegram.filter.queries[0][1]",
		},
		{
			name: "duplicate channel",
			change: func(cfg *AppConfig) {
				cfg.Telegram.Filter.Channels = []string{"samplechannel", "SAMPLECHANNEL"}
			},
			want: "duplicated",
		},
		{
			name: "invalid channel",
			change: func(cfg *AppConfig) {
				cfg.Telegram.Filter.Channels = []string{"not a channel"}
			},
			want: "valid public channel",
		},
		{
			name: "missing bot token",
			change: func(cfg *AppConfig) {
				cfg.Telegram.BotToken = ""
			},
			want: "telegram.bot_token",
		},
		{
			name: "missing chat id",
			change: func(cfg *AppConfig) {
				cfg.Telegram.ChatID = ""
			},
			want: "telegram.chat_id",
		},
	}

	for _, tc := range tests {
		t.Run(tc.name, func(t *testing.T) {
			cfg := base()
			tc.change(&cfg)
			err := cfg.Validate()
			if err == nil || !strings.Contains(err.Error(), tc.want) {
				t.Fatalf("Validate() = %v, want substring %q", err, tc.want)
			}
		})
	}
}

func TestNormalizeTelegramChannel(t *testing.T) {
	tests := []struct {
		input string
		want  string
	}{
		{input: "samplechannel", want: "samplechannel"},
		{input: "@SAMPLECHANNEL", want: "samplechannel"},
		{input: "https://t.me/samplechannel", want: "samplechannel"},
		{input: "https://t.me/s/samplechannel?before=123", want: "samplechannel"},
		{input: "t.me/samplechannel/45872", want: "samplechannel"},
		{input: "telegram.me/samplechanneltwo", want: "samplechanneltwo"},
	}
	for _, tc := range tests {
		t.Run(tc.input, func(t *testing.T) {
			got, err := NormalizeTelegramChannel(tc.input)
			if err != nil {
				t.Fatalf("NormalizeTelegramChannel() error: %v", err)
			}
			if got != tc.want {
				t.Fatalf("got %q, want %q", got, tc.want)
			}
		})
	}

	for _, input := range []string{"", "@", "https://example.com/channel", "https://t.me/+abc", "not a channel"} {
		if _, err := NormalizeTelegramChannel(input); err == nil {
			t.Fatalf("expected %q to fail", input)
		}
	}
}
