package omnitray

import (
	"os"
	"path/filepath"
	"testing"
	"time"
)

func TestExpandPathTilde(t *testing.T) {
	result := ExpandPath("~/test/path")
	home, _ := os.UserHomeDir()
	expected := filepath.Join(home, "test", "path")
	if result != expected {
		t.Errorf("expected %q, got %q", expected, result)
	}
}

func TestShellQuote(t *testing.T) {
	cases := []struct {
		input    string
		expected string
	}{
		{"", "''"},
		{"hello", "hello"},
		{"hello world", "'hello world'"},
		{"it's", "'it'\\''s'"},
		{"echo; rm -rf /", "'echo; rm -rf /'"},
		{"$HOME", "'$HOME'"},
		{"file(name).txt", "'file(name).txt'"},
	}
	for _, tc := range cases {
		if got := ShellQuote(tc.input); got != tc.expected {
			t.Errorf("ShellQuote(%q) = %q, want %q", tc.input, got, tc.expected)
		}
	}
}

func TestFormatRelativeTimeRanges(t *testing.T) {
	cases := []struct {
		ago  time.Duration
		want string
	}{
		{0, "0s"},
		{30 * time.Second, "30s"},
		{59 * time.Second, "59s"},
		{60 * time.Second, "1m"},
		{5 * time.Minute, "5m"},
		{59 * time.Minute, "59m"},
		{time.Hour, "1h"},
		{23 * time.Hour, "23h"},
		{24 * time.Hour, "1d"},
		{72 * time.Hour, "3d"},
	}
	for _, tc := range cases {
		got := FormatRelativeTime(time.Now().Add(-tc.ago))
		if got != tc.want {
			t.Errorf("FormatRelativeTime(-%v) = %q, want %q", tc.ago, got, tc.want)
		}
	}
}

func TestFormatRelativeTimeFuture(t *testing.T) {
	got := FormatRelativeTime(time.Now().Add(time.Hour))
	if got != "0s" {
		t.Errorf("expected 0s for future time, got %q", got)
	}
}

func TestExpandPathTildeOnly(t *testing.T) {
	result := ExpandPath("~")
	home, _ := os.UserHomeDir()
	if result != home {
		t.Errorf("expected %q, got %q", home, result)
	}
}
