// Package desktopnotify sends non-blocking, normal-urgency desktop notices.
package desktopnotify

import (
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
