// Checks rclone provider status and reports degradation.

package watcher

import (
	"context"
	"io"
	"net/http"
	"strings"
	"time"

	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/config"
)

const (
	dropboxStatusURL      = "https://status.dropbox.com/api/v2/status.json"
	providerStatusTimeout = 5 * time.Second
	// a broken endpoint cannot stall the check or grow memory without bound.
	providerStatusBodyLimit = 64 << 10
)

var providerStatusClient = &http.Client{Timeout: providerStatusTimeout}

var degradedStatusTerms = []string{
	"degrad",
	"outage",
	"fail",
	"unavailable",
	"disruption",
	"incident",
	"maintenance",
}

func providerStatusURL(backend string) string {
	if strings.EqualFold(strings.TrimSpace(backend), "dropbox") {
		return dropboxStatusURL
	}
	return ""
}

func providerStatusDegraded(ctx context.Context, client *http.Client, url string) bool {
	request, err := http.NewRequestWithContext(ctx, http.MethodGet, url, nil)
	if err != nil {
		return false
	}
	response, err := client.Do(request)
	if err != nil {
		return false
	}
	defer func() { _ = response.Body.Close() }()
	if response.StatusCode < http.StatusOK || response.StatusCode >= http.StatusMultipleChoices {
		return false
	}
	body, err := io.ReadAll(io.LimitReader(response.Body, providerStatusBodyLimit))
	if err != nil {
		return false
	}
	return statusTextDegraded(string(body))
}

func statusTextDegraded(text string) bool {
	text = strings.ToLower(text)
	for _, term := range degradedStatusTerms {
		if strings.Contains(text, term) {
			return true
		}
	}
	return false
}

func (w *Watcher) checkProviderStatus(localPath string) {
	remote := configForPath(w.Cfg, localPath)
	if remote == nil {
		return
	}
	url := providerStatusURL(config.RcloneBackendType(
		w.rcloneConfigPath(localPath),
		config.GetRootRemote(remote.RemotePath),
	))
	if url == "" {
		return
	}
	go func() {
		ctx, cancel := context.WithTimeout(context.Background(), providerStatusTimeout)
		defer cancel()
		degraded := providerStatusDegraded(ctx, providerStatusClient, url)
		w.withRemoteState(localPath, func(rs *RemoteState) {
			// never resurrect a degraded notice after recovery.
			if rs.ConsecutiveErrors > 0 {
				rs.ProviderDegraded = degraded
			}
		})
		w.emitStatusUpdate()
	}()
}
