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
		"twitch_notifier:",
		"  telegram_bot_token: token",
		"  telegram_chat_id: 123",
		"telegram_filter:",
		"  enabled: true",
		"  polling_interval: 45s",
		"  channels:",
		"    - https://t.me/samplechannel",
		"    - \"@samplechanneltwo\"",
		"    - t.me/ExampleChannel/123",
		"  queries:",
		"    - [\"Sample Game\"]",
		"    - [wireless, \" headphones \"]",
	}, "\n")
	if err := os.WriteFile(configPath, []byte(data), 0o644); err != nil {
		t.Fatalf("failed to write config: %v", err)
	}

	cfg, err := Load(configPath)
	if err != nil {
		t.Fatalf("Load() failed: %v", err)
	}
	filter := cfg.TelegramFilter
	if !filter.Enabled {
		t.Fatal("expected telegram_filter enabled")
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

func TestValidateRejectsInvalidTelegramFilterConfig(t *testing.T) {
	base := func() AppConfig {
		cfg := DefaultConfig()
		cfg.TwitchNotifier.TelegramBotToken = "token"
		cfg.TwitchNotifier.TelegramChatID = "123"
		cfg.TelegramFilter = TelegramFilterConfig{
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
			change: func(cfg *AppConfig) { cfg.TelegramFilter.Channels = nil },
			want:   "telegram_filter.channels",
		},
		{
			name:   "missing queries",
			change: func(cfg *AppConfig) { cfg.TelegramFilter.Queries = nil },
			want:   "telegram_filter.queries",
		},
		{
			name: "empty query term",
			change: func(cfg *AppConfig) {
				cfg.TelegramFilter.Queries = [][]string{{"wireless", " "}}
			},
			want: "telegram_filter.queries[0][1]",
		},
		{
			name: "duplicate channel",
			change: func(cfg *AppConfig) {
				cfg.TelegramFilter.Channels = []string{"samplechannel", "SAMPLECHANNEL"}
			},
			want: "duplicated",
		},
		{
			name: "invalid channel",
			change: func(cfg *AppConfig) {
				cfg.TelegramFilter.Channels = []string{"not a channel"}
			},
			want: "valid public channel",
		},
		{
			name: "missing bot token",
			change: func(cfg *AppConfig) {
				cfg.TwitchNotifier.TelegramBotToken = ""
			},
			want: "telegram_bot_token",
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
