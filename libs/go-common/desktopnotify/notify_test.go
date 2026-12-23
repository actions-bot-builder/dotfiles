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

func TestSendActionUsesClickableButtonAndReturnsChosenAction(t *testing.T) {
	if runtime.GOOS == "windows" {
		t.Skip("the notify-send helper is a Unix desktop command")
	}

	binDir := t.TempDir()
	capture := filepath.Join(t.TempDir(), "args")
	helper := filepath.Join(binDir, "notify-send")
	script := "#!/bin/sh\nprintf '%s\\n' \"$@\" > \"$NOTIFY_CAPTURE\"\nprintf 'Update\\n'\n"
	if err := os.WriteFile(helper, []byte(script), 0o700); err != nil {
		t.Fatal(err)
	}
	t.Setenv("PATH", binDir)
	t.Setenv("NOTIFY_CAPTURE", capture)

	selected, err := SendAction(context.Background(), "MyToolbox", "Update available: MyToolbox",
		"MyToolbox v0.0.2 is available", "", "Update", "Update", 0)
	if err != nil {
		t.Fatal(err)
	}
	if selected != "Update" {
		t.Fatalf("selected action = %q, want Update", selected)
	}

	got, err := os.ReadFile(capture)
	if err != nil {
		t.Fatal(err)
	}
	want := "--urgency=critical\n--app-name=MyToolbox\n--icon=system-software-update\n--action=Update=Update\n--wait\nUpdate available: MyToolbox\nMyToolbox v0.0.2 is available\n"
	if string(got) != want {
		t.Fatalf("notify-send arguments = %q, want %q", got, want)
	}
}

func TestSendActionReturnsEmptyWhenDismissed(t *testing.T) {
	if runtime.GOOS == "windows" {
		t.Skip("the notify-send helper is a Unix desktop command")
	}

	binDir := t.TempDir()
	helper := filepath.Join(binDir, "notify-send")
	if err := os.WriteFile(helper, []byte("#!/bin/sh\nexit 0\n"), 0o700); err != nil {
		t.Fatal(err)
	}
	t.Setenv("PATH", binDir)

	selected, err := SendAction(context.Background(), "MyToolbox", "Update available: MyToolbox",
		"body", "system-software-update", "Update", "Update", time.Minute)
	if err != nil {
		t.Fatal(err)
	}
	if selected != "" {
		t.Fatalf("dismissed action = %q, want empty", selected)
	}
}

func TestSendActionRejectsMissingAction(t *testing.T) {
	_, err := SendAction(context.Background(), "MyToolbox", "Update available", "body", "", "", "Update", 0)
	if err == nil || !strings.Contains(err.Error(), "action key and label are required") {
		t.Fatalf("SendAction error = %v, want missing action error", err)
	}
}

func TestNotifyDevStartupFormatsCriticalReplaceArgumentsAndPersistsID(t *testing.T) {
	if runtime.GOOS == "windows" {
		t.Skip("the notify-send helper is a Unix desktop command")
	}

	binDir := t.TempDir()
	capture := filepath.Join(t.TempDir(), "args")
	helper := filepath.Join(binDir, "notify-send")
	script := "#!/bin/sh\nprintf '%s\\n' \"$@\" > \"$NOTIFY_CAPTURE\"\nprintf '4242\\n'\n"
	if err := os.WriteFile(helper, []byte(script), 0o700); err != nil {
		t.Fatal(err)
	}
	t.Setenv("PATH", binDir)
	t.Setenv("NOTIFY_CAPTURE", capture)
	runtimeDir := t.TempDir()

	ctx, cancel := context.WithTimeout(context.Background(), time.Second)
	defer cancel()
	if err := notifyDevStartup(ctx, "watchlistd", DevNotifyIDWatchlistd, runtimeDir); err != nil {
		t.Fatal(err)
	}

	got, err := os.ReadFile(capture)
	if err != nil {
		t.Fatal(err)
	}
	want := "-a\nwatchlistd\n-u\ncritical\n-r\n910001\n-p\nwatchlistd (DEVELOPMENT)\nRunning development build\n"
	if string(got) != want {
		t.Fatalf("notify-send arguments = %q, want %q", got, want)
	}

	idPath := filepath.Join(runtimeDir, "watchlistd-dev-notify.id")
	persisted, err := os.ReadFile(idPath)
	if err != nil {
		t.Fatal(err)
	}
	if strings.TrimSpace(string(persisted)) != "4242" {
		t.Fatalf("persisted ID = %q, want 4242", persisted)
	}

	if err := notifyDevStartup(ctx, "watchlistd", DevNotifyIDWatchlistd, runtimeDir); err != nil {
		t.Fatal(err)
	}
	got, err = os.ReadFile(capture)
	if err != nil {
		t.Fatal(err)
	}
	want = "-a\nwatchlistd\n-u\ncritical\n-r\n4242\n-p\nwatchlistd (DEVELOPMENT)\nRunning development build\n"
	if string(got) != want {
		t.Fatalf("second notify-send arguments = %q, want persisted replace ID %q", got, want)
	}
}

func TestNotifyDevStartupUsesSanitizedAppSlugForIDFile(t *testing.T) {
	if runtime.GOOS == "windows" {
		t.Skip("the notify-send helper is a Unix desktop command")
	}

	binDir := t.TempDir()
	helper := filepath.Join(binDir, "notify-send")
	if err := os.WriteFile(helper, []byte("#!/bin/sh\nprintf '9001\\n'\n"), 0o700); err != nil {
		t.Fatal(err)
	}
	t.Setenv("PATH", binDir)
	runtimeDir := t.TempDir()
	if err := notifyDevStartup(context.Background(), "My Toolbox", DevNotifyIDMyToolbox, runtimeDir); err != nil {
		t.Fatal(err)
	}
	if _, err := os.Stat(filepath.Join(runtimeDir, "my-toolbox-dev-notify.id")); err != nil {
		t.Fatalf("expected sanitized ID file: %v", err)
	}
}

func TestNotifyDevStartupIsNoOpWithoutDevBuildOrInTests(t *testing.T) {
	t.Setenv("DOTFILES_SKIP_DEV_NOTIFY", "1")
	if err := NotifyDevStartup(context.Background(), "watchlistd", DevNotifyIDWatchlistd); err != nil {
		t.Fatalf("NotifyDevStartup error = %v, want nil", err)
	}
}
