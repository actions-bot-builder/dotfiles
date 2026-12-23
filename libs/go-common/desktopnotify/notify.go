// Package desktopnotify sends non-blocking desktop notices.
package desktopnotify

import (
	"bytes"
	"context"
	"fmt"
	"os/exec"
	"strings"
	"time"
)

// SendNormal sends one desktop notification through the session's freedesktop
// notification service and asks it to stay visible for expireAfter; zero uses
// the server's default. The caller owns the process deadline.
func SendNormal(ctx context.Context, appName, title, body string, expireAfter time.Duration) error {
	if ctx == nil {
		return fmt.Errorf("send desktop notification: context is nil")
	}
	if strings.TrimSpace(appName) == "" || strings.TrimSpace(title) == "" {
		return fmt.Errorf("send desktop notification: app name and title are required")
	}
	args := []string{"--urgency=normal", "--app-name=" + appName, "--icon=dialog-warning"}
	if expireAfter > 0 {
		args = append(args, fmt.Sprintf("--expire-time=%d", expireAfter.Milliseconds()))
	}
	args = append(args, title, body)
	output, err := exec.CommandContext(ctx, "notify-send", args...).CombinedOutput()
	if err != nil {
		if detail := strings.TrimSpace(string(output)); detail != "" {
			return fmt.Errorf("notify-send: %w: %s", err, detail)
		}
		return fmt.Errorf("notify-send: %w", err)
	}
	return nil
}

// SendAction sends one critical-urgency desktop notification with a clickable
// action and waits until the notification is dismissed or the action is
// selected. Critical urgency keeps update-action toasts visible on desktops
// such as KDE Plasma until the user acts or dismisses them. It returns the
// selected action key, or an empty string when the notification was dismissed.
// notify-send's --action flag implies --wait. The caller owns the process
// deadline through ctx.
func SendAction(ctx context.Context, appName, title, body, icon, actionKey, actionLabel string, expireAfter time.Duration) (string, error) {
	if ctx == nil {
		return "", fmt.Errorf("send desktop notification: context is nil")
	}
	if strings.TrimSpace(appName) == "" || strings.TrimSpace(title) == "" {
		return "", fmt.Errorf("send desktop notification: app name and title are required")
	}
	if strings.TrimSpace(actionKey) == "" || strings.TrimSpace(actionLabel) == "" {
		return "", fmt.Errorf("send desktop notification: action key and label are required")
	}
	if strings.TrimSpace(icon) == "" {
		icon = "system-software-update"
	}
	args := []string{"--urgency=critical", "--app-name=" + appName, "--icon=" + icon}
	if expireAfter > 0 {
		args = append(args, fmt.Sprintf("--expire-time=%d", expireAfter.Milliseconds()))
	}
	args = append(args, "--action="+actionKey+"="+actionLabel, "--wait", title)
	if body != "" {
		args = append(args, body)
	}
	cmd := exec.CommandContext(ctx, "notify-send", args...)
	var stdout, stderr bytes.Buffer
	cmd.Stdout = &stdout
	cmd.Stderr = &stderr
	if err := cmd.Run(); err != nil {
		if detail := strings.TrimSpace(stderr.String()); detail != "" {
			return "", fmt.Errorf("notify-send: %w: %s", err, detail)
		}
		return "", fmt.Errorf("notify-send: %w", err)
	}
	for _, line := range strings.Split(stdout.String(), "\n") {
		if selected := strings.TrimSpace(line); selected != "" {
			return selected, nil
		}
	}
	return "", nil
}
