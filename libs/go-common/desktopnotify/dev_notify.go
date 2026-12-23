// Development-build desktop startup notifications.

package desktopnotify

import (
	"context"
	"fmt"
	"os"
	"os/exec"
	"path/filepath"
	"strconv"
	"strings"
)

// Reserved replace IDs for development startup notifications. Each daemon
// keeps one critical notification that is replaced on restart instead of
// stacking a new toast every time it starts.
const (
	DevNotifyIDWatchlistd                 uint32 = 910001
	DevNotifyIDMyToolbox                  uint32 = 910002
	DevNotifyIDWatchers                   uint32 = 910003
	DevNotifyIDEverythingSearchHDDIndexer uint32 = 910004
	DevNotifyIDHeadlessSoundboard         uint32 = 910005
)

// NotifyDevStartup replaces the app's development-build notification when this
// binary was built with `-tags dev`. Production builds, tests, and one-shot CLI
// paths are no-ops. Failures are non-fatal and returned for optional logging.
func NotifyDevStartup(ctx context.Context, appName string, replaceID uint32) error {
	if !DevelopmentBuild || isTestProcess() {
		return nil
	}
	return notifyDevStartup(ctx, appName, replaceID, devNotifyRuntimeDir())
}

func isTestProcess() bool {
	if strings.TrimSpace(os.Getenv("DOTFILES_SKIP_DEV_NOTIFY")) != "" {
		return true
	}
	return strings.HasSuffix(filepath.Base(os.Args[0]), ".test")
}

func devNotifyRuntimeDir() string {
	if runtimeDir := strings.TrimSpace(os.Getenv("XDG_RUNTIME_DIR")); runtimeDir != "" {
		return runtimeDir
	}
	return os.TempDir()
}

func devNotifySlug(appName string) string {
	var builder strings.Builder
	previousDash := false
	for _, r := range strings.ToLower(strings.TrimSpace(appName)) {
		switch {
		case r >= 'a' && r <= 'z', r >= '0' && r <= '9':
			builder.WriteRune(r)
			previousDash = false
		case !previousDash:
			builder.WriteByte('-')
			previousDash = true
		}
	}
	slug := strings.Trim(builder.String(), "-")
	if slug == "" {
		return "app"
	}
	return slug
}

func devNotifyIDPath(runtimeDir, appName string) string {
	return filepath.Join(runtimeDir, devNotifySlug(appName)+"-dev-notify.id")
}

func readDevNotifyID(path string) uint32 {
	content, err := os.ReadFile(path)
	if err != nil {
		return 0
	}
	value, err := strconv.ParseUint(strings.TrimSpace(string(content)), 10, 32)
	if err != nil {
		return 0
	}
	return uint32(value)
}

func writeDevNotifyID(path string, id uint32) {
	if id == 0 {
		return
	}
	directory := filepath.Dir(path)
	if err := os.MkdirAll(directory, 0o700); err != nil {
		return
	}
	temporary, err := os.CreateTemp(directory, ".dev-notify-id-*")
	if err != nil {
		return
	}
	temporaryPath := temporary.Name()
	defer func() {
		_ = os.Remove(temporaryPath)
	}()
	if err := temporary.Chmod(0o600); err != nil {
		_ = temporary.Close()
		return
	}
	if _, err := fmt.Fprintf(temporary, "%d\n", id); err != nil {
		_ = temporary.Close()
		return
	}
	if err := temporary.Close(); err != nil {
		return
	}
	_ = os.Rename(temporaryPath, path)
}

// notifyDevStartup is the injectable core so tests can use a mocked
// notify-send in PATH and a temporary runtime directory without needing the
// dev build tag on the test binary.
func notifyDevStartup(ctx context.Context, appName string, baseID uint32, runtimeDir string) error {
	if ctx == nil {
		ctx = context.Background()
	}
	appName = strings.TrimSpace(appName)
	if appName == "" || baseID == 0 {
		return fmt.Errorf("development notification: app name and replace ID are required")
	}
	title := appName + " (DEVELOPMENT)"
	replaceID := baseID
	if strings.TrimSpace(runtimeDir) != "" {
		idPath := devNotifyIDPath(runtimeDir, appName)
		if persisted := readDevNotifyID(idPath); persisted != 0 {
			replaceID = persisted
		}
	}
	args := []string{
		"-a", appName,
		"-u", "critical",
		"-r", strconv.FormatUint(uint64(replaceID), 10),
		"-p",
		title,
		"Running development build",
	}
	command := exec.CommandContext(ctx, "notify-send", args...)
	output, err := command.Output()
	if err != nil {
		return fmt.Errorf("notify-send: %w", err)
	}
	if strings.TrimSpace(runtimeDir) == "" {
		return nil
	}
	for _, line := range strings.Split(string(output), "\n") {
		line = strings.TrimSpace(line)
		if line == "" {
			continue
		}
		id, parseErr := strconv.ParseUint(line, 10, 32)
		if parseErr == nil && id != 0 {
			writeDevNotifyID(devNotifyIDPath(runtimeDir, appName), uint32(id))
			break
		}
	}
	return nil
}
