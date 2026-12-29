// Formats the RSS feed and opens it in a kdialog text viewer.

package rss

import (
	"context"
	"fmt"
	"os/exec"
	"strings"
	"time"

	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray"
)

const (
	feedDialogTitle  = "RSS Feed"
	feedDialogWidth  = "900"
	feedDialogHeight = "600"
)

func formatFeedText(items []News) string {
	if len(items) == 0 {
		return "No RSS news available.\n"
	}
	var b strings.Builder
	for _, item := range items {
		title := strings.TrimSpace(item.Title)
		if title == "" {
			continue
		}
		fmt.Fprintf(&b, "%s\n", title)
		meta := strings.TrimSpace(item.Source)
		if !item.Published.IsZero() {
			stamp := item.Published.Local().Format(time.DateTime)
			if meta != "" {
				meta += " · "
			}
			meta += stamp
		}
		if meta != "" {
			fmt.Fprintf(&b, "  %s\n", meta)
		}
		if link := strings.TrimSpace(item.URL); link != "" {
			fmt.Fprintf(&b, "  %s\n", link)
		}
		b.WriteString("\n")
	}
	if b.Len() == 0 {
		return "No RSS news available.\n"
	}
	return b.String()
}

func showFeedKDialog(ctx context.Context, path string, items []News) error {
	if strings.TrimSpace(path) == "" {
		return fmt.Errorf("rss dialog path is empty")
	}
	if err := omnitray.WriteFileAtomic(path, []byte(formatFeedText(items)), 0o600); err != nil {
		return err
	}
	cmd := exec.CommandContext(ctx, "kdialog",
		"--title", feedDialogTitle,
		"--textbox", path,
		feedDialogWidth, feedDialogHeight,
	)
	if err := cmd.Run(); err != nil {
		return fmt.Errorf("kdialog: %w", err)
	}
	return nil
}
