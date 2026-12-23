// Sweeps public-link records whose remote shares disappeared.

package links

import (
	"context"
	"errors"
	"io"
	"net/http"
	"strings"
)

// probeBodyLimit is enough for a GET fallback to be closed cleanly without
// downloading a whole share page.
const probeBodyLimit = 4 << 10

// Sweep removes the records under remoteRoot whose share URL is definitively
// gone (404/410), which is what a provider reports after a link is revoked or
// expires in its web UI. Every other answer — 2xx, redirects, auth walls, rate
// limits, 5xx, timeouts — keeps the record: a link that cannot be verified is
// not a link that was revoked.
func Sweep(ctx context.Context, dir, remoteRoot string, client *http.Client) ([]string, error) {
	root := normalizeRoot(remoteRoot)
	if strings.TrimSpace(dir) == "" || root == "" {
		return nil, nil
	}
	if client == nil {
		client = http.DefaultClient
	}

	var removed []string
	var removeErrs []error
	for _, entry := range readAll(dir) {
		if normalizeRoot(entry.Record.RemoteRoot) != root {
			continue
		}
		if !shareGone(ctx, client, entry.Record.URL) {
			continue
		}
		// A new link for the same target can be recorded while the probe runs;
		// only delete the URL that was actually found gone.
		if current, ok := readEntry(dir, entry.Name); !ok || current.URL != entry.Record.URL {
			continue
		}
		if err := remove(dir, entry.Name); err != nil {
			removeErrs = append(removeErrs, err)
			continue
		}
		removed = append(removed, entry.Name)
	}
	return removed, errors.Join(removeErrs...)
}

func normalizeRoot(root string) string {
	return strings.TrimRight(strings.TrimSpace(root), "/")
}

func shareGone(ctx context.Context, client *http.Client, rawURL string) bool {
	if !strings.HasPrefix(rawURL, "http://") && !strings.HasPrefix(rawURL, "https://") {
		return false
	}

	status, err := probe(ctx, client, http.MethodHead, rawURL)
	if err != nil {
		return false
	}
	// Share pages are served by CDNs that support HEAD, but a backend that
	// rejects it should not disable the sweep for that provider.
	if status == http.StatusMethodNotAllowed || status == http.StatusNotImplemented {
		status, err = probe(ctx, client, http.MethodGet, rawURL)
		if err != nil {
			return false
		}
	}
	return status == http.StatusNotFound || status == http.StatusGone
}

func probe(ctx context.Context, client *http.Client, method, rawURL string) (int, error) {
	request, err := http.NewRequestWithContext(ctx, method, rawURL, nil)
	if err != nil {
		return 0, err
	}
	response, err := client.Do(request)
	if err != nil {
		return 0, err
	}
	defer func() { _ = response.Body.Close() }()
	_, _ = io.Copy(io.Discard, io.LimitReader(response.Body, probeBodyLimit))
	return response.StatusCode, nil
}
