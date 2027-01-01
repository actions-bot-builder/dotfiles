// Sends the Hacker News digest notification and renders its linked HTML digest.

package hackernews

import (
	"bytes"
	"context"
	"fmt"
	"html"
	"log/slog"
	"os/exec"
	"sort"
	"strings"
	"time"

	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray"
)

const (
	digestTitle        = "Hacker News Daily Digest"
	digestNotifyTitle  = "HackerNews digest available"
	digestNotifyBody   = "Today's digest is ready — click Open to view it."
	digestNotifyAction = "Open"
	digestNotifyApp    = "MyToolbox"
)

// notifyDigestAvailable starts a critical-urgency notification with an Open
// action and returns immediately. A catch-up digest often runs during session
// startup, so critical urgency keeps the toast visible until the user acts
// instead of letting a normal toast expire unseen. When the user selects Open,
// onOpen runs in a goroutine after notify-send reports the selected action. The
// caller owns the context deadline; cancellation terminates the waiting
// notify-send process.
func notifyDigestAvailable(ctx context.Context, onOpen func()) error {
	if ctx == nil {
		ctx = context.Background()
	}
	if err := ctx.Err(); err != nil {
		return err
	}
	cmd := exec.CommandContext(ctx, "notify-send",
		"--urgency=critical",
		"--app-name="+digestNotifyApp,
		"--icon=dialog-information",
		// Keep the Open action available after Plasma moves the toast to history.
		"--hint=boolean:resident:true",
		"--action="+digestNotifyAction+"="+digestNotifyAction,
		"--wait",
		digestNotifyTitle,
		digestNotifyBody,
	)
	var stdout, stderr bytes.Buffer
	cmd.Stdout = &stdout
	cmd.Stderr = &stderr
	if err := cmd.Start(); err != nil {
		return fmt.Errorf("notify-send: %w", err)
	}
	go func() {
		err := cmd.Wait()
		if ctx.Err() != nil {
			return
		}
		if err != nil {
			if detail := strings.TrimSpace(stderr.String()); detail != "" {
				slog.Warn("Hacker News: digest notification failed", "error", err, "detail", detail)
			} else {
				slog.Warn("Hacker News: digest notification failed", "error", err)
			}
			return
		}
		if selectedDigestAction(stdout.String()) == digestNotifyAction && onOpen != nil {
			onOpen()
		}
	}()
	return nil
}

func selectedDigestAction(output string) string {
	for _, line := range strings.Split(output, "\n") {
		if selected := strings.TrimSpace(line); selected == digestNotifyAction {
			return selected
		}
	}
	return ""
}

func writeDigestHTML(path string, stories []Story, digestAt time.Time) error {
	if strings.TrimSpace(path) == "" {
		return fmt.Errorf("hackernews digest path is empty")
	}
	return omnitray.WriteFileAtomic(path, []byte(renderDigestHTML(stories, digestAt)), 0o600)
}

func storyRecency(story Story) time.Time {
	if !story.PubDate.IsZero() {
		return story.PubDate
	}
	return story.SeenAt
}

func sortDigestStories(stories []Story) {
	sort.SliceStable(stories, func(i, j int) bool {
		if stories[i].Count != stories[j].Count {
			return stories[i].Count > stories[j].Count
		}
		recencyI, recencyJ := storyRecency(stories[i]), storyRecency(stories[j])
		if !recencyI.Equal(recencyJ) {
			return recencyI.After(recencyJ)
		}
		return stories[i].ID < stories[j].ID
	})
}

func formatRelativeTime(at, now time.Time) string {
	if at.IsZero() {
		return ""
	}
	if now.IsZero() {
		now = time.Now()
	}
	age := now.Sub(at)
	if age < 0 {
		age = 0
	}
	if age < time.Minute {
		return "just now"
	}
	if age < time.Hour {
		return fmt.Sprintf("%dm ago", int(age/time.Minute))
	}
	return fmt.Sprintf("%dh ago", int(age/time.Hour))
}

// dedupeStoriesByTitle drops later stories whose normalized titles match an
// earlier story case-insensitively, preserving priority order. Story IDs from
// dropped duplicates are returned so digest history can suppress them too.
func dedupeStoriesByTitle(stories []Story) ([]Story, []int) {
	unique := make([]Story, 0, len(stories))
	seenTitles := make([]string, 0, len(stories))
	var duplicateIDs []int
	for _, story := range stories {
		title := strings.Join(strings.Fields(story.Title), " ")
		if title != "" {
			duplicate := false
			for _, seen := range seenTitles {
				if strings.EqualFold(title, seen) {
					duplicate = true
					break
				}
			}
			if duplicate {
				if story.ID > 0 {
					duplicateIDs = append(duplicateIDs, story.ID)
				}
				continue
			}
			seenTitles = append(seenTitles, title)
		}
		unique = append(unique, story)
	}
	return unique, duplicateIDs
}

func renderDigestHTML(stories []Story, digestAt time.Time) string {
	stories = append([]Story(nil), stories...)
	sortDigestStories(stories)
	stories, _ = dedupeStoriesByTitle(stories)
	var b strings.Builder
	b.WriteString("<!doctype html>\n<html lang=\"en\">\n<head>\n<meta charset=\"utf-8\">\n")
	b.WriteString("<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">\n")
	fmt.Fprintf(&b, "<title>%s</title>\n", html.EscapeString(digestTitle))
	b.WriteString("<style>\n")
	b.WriteString(":root { color-scheme: dark; }\n")
	b.WriteString("html { background: #17191d; }\n")
	b.WriteString("body { font-family: system-ui, sans-serif; line-height: 1.55; max-width: 54rem; margin: 2rem auto; padding: 0 1rem; background: #17191d; color: #e6e8ec; }\n")
	b.WriteString("h1 { font-size: 1.35rem; color: #f5f7fa; }\n")
	b.WriteString("ol { padding-left: 1.5rem; }\n")
	b.WriteString("li { margin: 0.45rem 0; }\n")
	b.WriteString("a { color: #8ab4f8; }\n")
	b.WriteString("a:visited { color: #c9a7eb; }\n")
	b.WriteString(".pubdate { color: #a0a7b4; font-size: 0.9em; }\n")
	b.WriteString("</style>\n</head>\n<body>\n")
	fmt.Fprintf(&b, "<h1>Hacker News — top %d of the last 24h (%s)</h1>\n",
		len(stories), html.EscapeString(digestAt.Local().Format("2006-01-02")))
	b.WriteString("<ol>\n")
	for _, story := range stories {
		fmt.Fprintf(&b, "<li><a href=\"%s\" target=\"_blank\" rel=\"noopener noreferrer\">%s</a>",
			html.EscapeString(story.CommentURL()), html.EscapeString(story.Title))
		published := story.PubDate
		if published.IsZero() {
			published = story.SeenAt
		}
		if relative := formatRelativeTime(published, digestAt); relative != "" {
			fmt.Fprintf(&b, " <span class=\"pubdate\">%s</span>", html.EscapeString(relative))
		}
		b.WriteString("</li>\n")
	}
	b.WriteString("</ol>\n</body>\n</html>\n")
	return b.String()
}
