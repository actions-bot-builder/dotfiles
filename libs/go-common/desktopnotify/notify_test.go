package desktopnotify

import (
	"context"
	"os"
	"path/filepath"
	"runtime"
	"strings"
	"testing"
	"time"
)

func TestSendNormalUsesNormalUrgencyAndPassesTextAsArguments(t *testing.T) {
	if runtime.GOOS == "windows" {
		t.Skip("the notify-send helper is a Unix desktop command")
	}

	binDir := t.TempDir()
	capture := filepath.Join(t.TempDir(), "args")
	helper := filepath.Join(binDir, "notify-send")
	script := "#!/bin/sh\nprintf '%s\\n' \"$@\" > \"$NOTIFY_CAPTURE\"\n"
	if err := os.WriteFile(helper, []byte(script), 0o700); err != nil {
		t.Fatal(err)
	}
	t.Setenv("PATH", binDir)
	t.Setenv("NOTIFY_CAPTURE", capture)

	ctx, cancel := context.WithTimeout(context.Background(), time.Second)
	defer cancel()
	if err := SendNormal(ctx, "MyMedia", "Watchlist needs attention", "Books is unavailable", 10*time.Second); err != nil {
		t.Fatal(err)
	}

	got, err := os.ReadFile(capture)
	if err != nil {
		t.Fatal(err)
	}
	want := "--urgency=normal\n--app-name=MyMedia\n--icon=dialog-warning\n--expire-time=10000\nWatchlist needs attention\nBooks is unavailable\n"
	if string(got) != want {
		t.Fatalf("notify-send arguments = %q, want %q", got, want)
	}
}

func TestSendNormalRejectsIncompletePayload(t *testing.T) {
	err := SendNormal(context.Background(), "MyMedia", " \n", "body", 0)
	if err == nil || !strings.Contains(err.Error(), "app name and title are required") {
		t.Fatalf("SendNormal error = %v, want missing title error", err)
	}
}
