// Reports integrity and storage failures to health and desktop notifications.

package core

import (
	"context"
	"log/slog"
	"os"
	"time"

	"github.com/actions-bot-builder/dotfiles/libs/go-common/desktopnotify"
)

const (
	desktopNotificationSendTimeout = 2 * time.Second
	desktopNotificationDuration    = 10 * time.Second
)

// reportOperationalIssue records the issue for /api/health and notifies once
// when a new integrity or export failure appears. Repeated identical failures
// keep the footer status current without flooding the desktop.
func ReportOperationalIssue(ctx context.Context, health *BackgroundHealth, job BackgroundJob, title string, err error) bool {
	if health == nil || !health.Fail(job, err) {
		return false
	}
	go sendOperationalNotification(ctx, title, singleLine(err.Error()))
	return true
}

func sendOperationalNotification(ctx context.Context, title, detail string) {
	if os.Getenv("WATCHLISTD_DISABLE_DESKTOP_NOTIFICATIONS") == "1" {
		return
	}
	ctx, cancel := context.WithTimeout(context.WithoutCancel(ctx), desktopNotificationSendTimeout)
	defer cancel()
	if err := desktopnotify.SendNormal(ctx, "MyMedia", title, detail, desktopNotificationDuration); err != nil {
		slog.Debug("Watchlist: desktop notification unavailable", "error", err)
	}
}
