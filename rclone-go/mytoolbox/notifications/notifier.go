// Fetches startup notifications from a GitHub Gist and deduplicates them.

package notifications

import (
	"context"
	"errors"
	"fmt"
	"log/slog"
	"maps"
	"net/http"
	"net/url"
	"os"
	"os/exec"
	"path/filepath"
	"slices"
	"strings"
	"time"

	"github.com/actions-bot-builder/dotfiles/libs/go-common/ghauth"
	"github.com/actions-bot-builder/dotfiles/libs/go-common/httputil"
	"github.com/actions-bot-builder/dotfiles/rclone-go/mytoolbox/config"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray"
)

const (
	notificationsFilename = "notifications.txt"
	notificationTitle     = "Global notification"
	defaultGitHubAPIBase  = "https://api.github.com"
	defaultFetchAttempts  = 3
	defaultRetryDelay     = 5 * time.Second
)

type Notifier struct {
	cfg           *config.AppConfig
	statePath     string
	client        *http.Client
	githubBase    string
	fetchAttempts int
	retryDelay    time.Duration
	sendNotify    func(ctx context.Context, title, body string) error
}

func NewNotifier(cfg *config.AppConfig) *Notifier {
	return &Notifier{
		cfg:           cfg,
		statePath:     defaultStatePath(),
		client:        &http.Client{Timeout: 15 * time.Second},
		githubBase:    defaultGitHubAPIBase,
		fetchAttempts: defaultFetchAttempts,
		retryDelay:    defaultRetryDelay,
		sendNotify:    defaultSendCriticalNotification,
	}
}

func defaultStatePath() string {
	return filepath.Join(config.AppDataDir(), notificationsFilename)
}

// SyncAndNotify fetches gist notification lines, notifies unseen lines once,
// and persists only lines that were actually delivered (deduplicated) so failed
// deliveries are retried on the next startup.
func (n *Notifier) SyncAndNotify(ctx context.Context) error {
	if n.cfg == nil || !n.cfg.GlobalNotifications.Enabled {
		return nil
	}
	if strings.TrimSpace(n.cfg.GlobalNotifications.Gist) == "" {
		return nil
	}

	existingRaw, existed, err := readStateFile(n.statePath)
	if err != nil {
		return err
	}
	persisted := parseNotificationLines(existingRaw)
	seen := make(map[string]struct{}, len(persisted))
	for _, line := range persisted {
		seen[line] = struct{}{}
	}

	rawGist, err := n.fetchGistWithRetry(ctx)
	if err != nil {
		return err
	}

	incoming := parseNotificationLines(rawGist)
	needsWrite := !existed || formatNotificationLines(persisted) != existingRaw
	for _, line := range incoming {
		if ctx.Err() != nil {
			break
		}
		if _, alreadySeen := seen[line]; alreadySeen {
			continue
		}
		if sendErr := n.sendNotify(ctx, notificationTitle, line); sendErr != nil {
			slog.Warn("Global notifications: failed to deliver notification", "error", sendErr)
			continue
		}
		seen[line] = struct{}{}
		persisted = append(persisted, line)
		needsWrite = true
	}

	if needsWrite {
		if writeErr := omnitray.WriteFileAtomic(n.statePath, []byte(formatNotificationLines(persisted)), 0o600); writeErr != nil {
			return fmt.Errorf("write notifications state %s: %w", n.statePath, writeErr)
		}
	}
	return ctx.Err()
}

func (n *Notifier) fetchGistWithRetry(ctx context.Context) (string, error) {
	attempts := max(n.fetchAttempts, 1)
	var lastErr error
	for attempt := 1; attempt <= attempts; attempt++ {
		if attempt > 1 {
			if !omnitray.SleepContext(ctx, n.retryDelay) {
				return "", ctx.Err()
			}
		}
		content, retryable, err := n.fetchGistOnce(ctx)
		if err == nil {
			return content, nil
		}
		lastErr = err
		if !retryable || ctx.Err() != nil {
			break
		}
	}
	return "", lastErr
}

func (n *Notifier) fetchGistOnce(ctx context.Context) (string, bool, error) {
	fetchURL, isRaw, sendGitHubAuth, err := resolveGistTarget(n.cfg.GlobalNotifications.Gist, n.githubBase)
	if err != nil {
		return "", false, err
	}

	opts := []httputil.Option{httputil.Header("User-Agent", "mytoolbox-notifications")}
	if !isRaw {
		opts = append(opts, httputil.Header("Accept", "application/vnd.github+json"))
	}
	if sendGitHubAuth {
		if token := ghauth.Token(); token != "" {
			opts = append(opts, httputil.BearerAuth(token))
		}
	}

	if isRaw {
		body, status, reqErr := httputil.Get(ctx, n.client, fetchURL, opts...)
		if reqErr != nil {
			return "", isRetryableFetchError(status, reqErr), reqErr
		}
		return string(body), false, nil
	}

	var gist gistAPIResponse
	status, reqErr := httputil.GetJSON(ctx, n.client, fetchURL, &gist, opts...)
	if reqErr != nil {
		return "", isRetryableFetchError(status, reqErr), reqErr
	}
	return n.extractGistContent(ctx, &gist, opts)
}

type gistAPIResponse struct {
	Files map[string]gistAPIFile `json:"files"`
}

type gistAPIFile struct {
	Content   string `json:"content"`
	Truncated bool   `json:"truncated"`
	RawURL    string `json:"raw_url"`
}

func (n *Notifier) extractGistContent(ctx context.Context, gist *gistAPIResponse, authOpts []httputil.Option) (string, bool, error) {
	if len(gist.Files) == 0 {
		return "", false, nil
	}

	targetFile := strings.TrimSpace(n.cfg.GlobalNotifications.File)
	if targetFile != "" {
		file, ok := gist.Files[targetFile]
		if !ok {
			return "", false, fmt.Errorf("gist file %q not found", targetFile)
		}
		return n.resolveGistFileContent(ctx, file, authOpts)
	}

	var parts []string
	for _, name := range slices.Sorted(maps.Keys(gist.Files)) {
		content, retryable, err := n.resolveGistFileContent(ctx, gist.Files[name], authOpts)
		if err != nil {
			return "", retryable, err
		}
		if content != "" {
			parts = append(parts, content)
		}
	}
	return strings.Join(parts, "\n"), false, nil
}

func (n *Notifier) resolveGistFileContent(ctx context.Context, file gistAPIFile, authOpts []httputil.Option) (string, bool, error) {
	if file.Truncated && file.RawURL != "" {
		body, status, err := httputil.Get(ctx, n.client, file.RawURL, authOpts...)
		if err != nil {
			return "", isRetryableFetchError(status, err), err
		}
		return string(body), false, nil
	}
	return file.Content, false, nil
}

func resolveGistTarget(gistRef, githubBase string) (targetURL string, isRaw bool, sendGitHubAuth bool, err error) {
	trimmed := strings.TrimSpace(gistRef)
	if trimmed == "" {
		return "", false, false, errors.New("gist reference is empty")
	}
	base := strings.TrimRight(githubBase, "/")
	if !strings.Contains(trimmed, "://") {
		return fmt.Sprintf("%s/gists/%s", base, url.PathEscape(trimmed)), false, true, nil
	}

	parsed, err := url.Parse(trimmed)
	if err != nil {
		return "", false, false, fmt.Errorf("invalid gist URL %q: %w", trimmed, err)
	}
	host := strings.ToLower(parsed.Hostname())
	switch host {
	case "gist.github.com":
		segments := nonEmptyPathSegments(parsed.Path)
		if len(segments) == 0 {
			return "", false, false, fmt.Errorf("gist URL %q is missing a gist ID", trimmed)
		}
		if slices.Contains(segments, "raw") {
			return trimmed, true, true, nil
		}
		gistID := segments[len(segments)-1]
		return fmt.Sprintf("%s/gists/%s", base, url.PathEscape(gistID)), false, true, nil
	case "api.github.com":
		return trimmed, false, true, nil
	case "gist.githubusercontent.com":
		return trimmed, true, true, nil
	default:
		return trimmed, true, false, nil
	}
}

func nonEmptyPathSegments(path string) []string {
	var segments []string
	for _, part := range strings.Split(path, "/") {
		if part != "" {
			segments = append(segments, part)
		}
	}
	return segments
}

func isRetryableFetchError(status int, err error) bool {
	if err == nil {
		return false
	}
	if status == 0 {
		return true
	}
	return status == http.StatusRequestTimeout || status == http.StatusTooManyRequests || status >= http.StatusInternalServerError
}

func readStateFile(path string) (string, bool, error) {
	data, err := os.ReadFile(path)
	if errors.Is(err, os.ErrNotExist) {
		return "", false, nil
	}
	if err != nil {
		return "", false, fmt.Errorf("read notifications state %s: %w", path, err)
	}
	return string(data), true, nil
}

func parseNotificationLines(raw string) []string {
	var lines []string
	seen := make(map[string]struct{})
	for _, line := range strings.Split(raw, "\n") {
		trimmed := strings.TrimSpace(line)
		if trimmed == "" {
			continue
		}
		if _, exists := seen[trimmed]; exists {
			continue
		}
		seen[trimmed] = struct{}{}
		lines = append(lines, trimmed)
	}
	return lines
}

func formatNotificationLines(lines []string) string {
	if len(lines) == 0 {
		return ""
	}
	return strings.Join(lines, "\n") + "\n"
}

func defaultSendCriticalNotification(ctx context.Context, title, body string) error {
	cmdCtx, cancel := context.WithTimeout(ctx, 10*time.Second)
	defer cancel()
	cmd := exec.CommandContext(cmdCtx, "notify-send", "-u", "critical", "-a", "MyToolbox", "--", title, body)
	out, err := cmd.CombinedOutput()
	if err != nil {
		detail := strings.TrimSpace(string(out))
		if detail != "" {
			return fmt.Errorf("notify-send: %w: %s", err, detail)
		}
		return fmt.Errorf("notify-send: %w", err)
	}
	return nil
}
