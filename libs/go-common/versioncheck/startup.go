// Runs the startup-only version check and update notification flow.

package versioncheck

import (
	"context"
	"fmt"
	"log/slog"
	"os/exec"
	"strings"

	"github.com/actions-bot-builder/dotfiles/libs/go-common/desktopnotify"
)

const (
	updateActionKey     = "Update"
	updateActionLabel   = "Update"
	updateNotifyIcon    = "system-software-update"
	installerExecutable = "commonui-installer"
)

// StartupOptions configures one startup-only update check.
type StartupOptions struct {
	// AppName is the display name used for the notification.
	AppName string
	Build   Build
	// Client defaults to NewClient(nil).
	Client *Client
	// NotifyAction defaults to desktopnotify.SendAction. It blocks until the
	// notification is dismissed or an action is selected.
	NotifyAction func(ctx context.Context, appName, title, body, actionKey, actionLabel string) (string, error)
	// OpenInstaller defaults to OpenInstaller.
	OpenInstaller func(component string) error
	Logger        *slog.Logger
}

// CheckAtStartup performs the startup update check once and, when a newer
// release is published with assets, shows a desktop notification with an
// "Update" button that opens the CommonUI Apps Installer on that component.
// Dirty, non-main, development, and unstamped builds never contact GitHub and
// never notify.
func CheckAtStartup(ctx context.Context, options StartupOptions) Result {
	if ctx == nil {
		ctx = context.Background()
	}
	logger := options.Logger
	if logger == nil {
		logger = slog.Default()
	}
	build := options.Build
	if ok, reason := Eligible(build); !ok {
		logger.Debug("VersionCheck: skipping startup update check",
			"component", build.Component, "reason", reason)
		return Result{LocalVersion: strings.TrimSpace(build.Version), Notice: reason}
	}

	client := options.Client
	if client == nil {
		client = NewClient(nil)
	}
	result := client.Check(ctx, build)
	if !result.UpdateAvailable {
		logger.Debug("VersionCheck: no published update",
			"component", build.Component, "notice", result.Notice)
		return result
	}

	logger.Info("VersionCheck: published update available",
		"component", build.Component,
		"installed", result.LocalVersion,
		"latest", result.RemoteVersion,
		"tag", result.ReleaseTag)

	notify := options.NotifyAction
	if notify == nil {
		notify = func(ctx context.Context, appName, title, body, actionKey, actionLabel string) (string, error) {
			return desktopnotify.SendAction(ctx, appName, title, body, updateNotifyIcon, actionKey, actionLabel, 0)
		}
	}
	appName := strings.TrimSpace(options.AppName)
	if appName == "" {
		appName = build.Component
	}
	title := "Update available: " + appName
	body := fmt.Sprintf("%s %s is available (installed %s). Click Update to open the CommonUI Apps Installer.",
		appName, result.RemoteVersion, result.LocalVersion)
	selected, err := notify(ctx, appName, title, body, updateActionKey, updateActionLabel)
	if err != nil {
		logger.Warn("VersionCheck: could not show update notification",
			"component", build.Component, "error", err)
		return result
	}
	if selected != updateActionKey {
		return result
	}

	openInstaller := options.OpenInstaller
	if openInstaller == nil {
		openInstaller = OpenInstaller
	}
	if err := openInstaller(build.Component); err != nil {
		logger.Warn("VersionCheck: could not open CommonUI Apps Installer",
			"component", build.Component, "error", err)
	}
	return result
}

// StartStartup launches CheckAtStartup in the background. Applications call it
// once from main so the published release is checked at startup only.
func StartStartup(ctx context.Context, options StartupOptions) {
	go CheckAtStartup(ctx, options)
}

// OpenInstaller opens the CommonUI Apps Installer GUI, preselected on the app
// in its release manager. The process is detached from this application so it
// survives the app closing.
func OpenInstaller(component string) error {
	installer, err := exec.LookPath(installerExecutable)
	if err != nil {
		return fmt.Errorf("%s not found in PATH: %w", installerExecutable, err)
	}
	var args []string
	if component = strings.TrimSpace(component); component != "" {
		args = append(args, "--app", component)
	}
	cmd := exec.Command(installer, args...)
	detachProcess(cmd)
	if err := cmd.Start(); err != nil {
		return fmt.Errorf("start %s: %w", installerExecutable, err)
	}
	if err := cmd.Process.Release(); err != nil {
		return fmt.Errorf("release %s process: %w", installerExecutable, err)
	}
	return nil
}
