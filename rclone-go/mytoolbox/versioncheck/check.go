package versioncheck

import (
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"log/slog"
	"net/http"
	"net/url"
	"time"

	"github.com/actions-bot-builder/dotfiles/libs/go-common/ghauth"
	"github.com/actions-bot-builder/dotfiles/libs/go-common/httputil"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray"
)

const (
	defaultGitHubRepoURL = "https://api.github.com/repos/actions-bot-builder/dotfiles"
	// versionCheckPath keeps changes to sibling rclone-go apps from invalidating
	// a MyToolbox build that still contains the latest MyToolbox source.
	versionCheckPath    = "rclone-go/mytoolbox"
	githubMediaTypeJSON = "application/vnd.github.v3+json"
	unknownCommit       = "unknown"

	// Bounds startup: this runs before any plugin initializes, so without a
	// deadline an offline machine retries forever and never comes up.
	defaultVerifyTimeout = 15 * time.Second
	// Spaces the attempts inside that budget.
	defaultRetryDelay = 5 * time.Second
)

type githubCompareStatus string

const (
	githubStatusAhead     githubCompareStatus = "ahead"
	githubStatusBehind    githubCompareStatus = "behind"
	githubStatusDiverged  githubCompareStatus = "diverged"
	githubStatusIdentical githubCompareStatus = "identical"
)

type githubCompareResponse struct {
	Status githubCompareStatus `json:"status"`
}

type githubCommitItem struct {
	Sha string `json:"sha"`
}

// CommitOrder says which side of a local/remote commit pair carries the newer
// work, as GitHub's compare API reports it.
type CommitOrder string

const (
	// RemoteAhead: origin has commits this build does not; the build is stale.
	RemoteAhead CommitOrder = "remote-ahead"
	// LocalAhead: the build has commits origin does not, so it is newer.
	LocalAhead CommitOrder = "local-ahead"
	// Diverged: both sides moved on independently.
	Diverged CommitOrder = "diverged"
	// Unverified: GitHub could not compare the pair, e.g. an unpushed build.
	Unverified CommitOrder = "unverified"
)

type Client struct {
	httpClient *http.Client
	repoURL    string
	retryDelay time.Duration
	// verifyTimeout caps how long WaitForMatch may spend asking GitHub.
	verifyTimeout time.Duration
}

func NewClient(httpClient *http.Client) *Client {
	if httpClient == nil {
		httpClient = &http.Client{Timeout: 15 * time.Second}
	}
	return &Client{
		httpClient:    httpClient,
		repoURL:       defaultGitHubRepoURL,
		retryDelay:    defaultRetryDelay,
		verifyTimeout: defaultVerifyTimeout,
	}
}

// WaitForMatch reports whether localCommit matches the remote commit that last
// touched versionCheckPath. Errors are retried only within the client's timeout;
// giving up returns (false, ""), which Compare turns into Unverified, not a
// mismatch.
func (c *Client) WaitForMatch(ctx context.Context, localCommit, repoPath string) (bool, string) {
	timeout := c.verifyTimeout
	if timeout <= 0 {
		timeout = defaultVerifyTimeout
	}
	ctx, cancel := context.WithTimeout(ctx, timeout)
	defer cancel()

	token := ghauth.Token()
	if token == "" {
		slog.Warn("VersionCheck: GH_TOKEN not found in environment or private repo .env, continuing without auth")
	}

	for ctx.Err() == nil {
		remoteCommit, ok := c.fetchRemoteCommit(ctx, token)
		if !ok {
			if !omnitray.SleepContext(ctx, c.retryDelay) {
				break
			}
			continue
		}

		slog.Debug("VersionCheck: Verified latest remote commit", "remote", remoteCommit, "local", localCommit)

		if localCommit == "" || localCommit == unknownCommit {
			slog.Warn("VersionCheck: Local commit hash is empty/unknown. Proceeding as a mismatch.")
			return false, remoteCommit
		}

		return localCommit == remoteCommit, remoteCommit
	}
	if errors.Is(ctx.Err(), context.DeadlineExceeded) {
		slog.Warn("VersionCheck: Could not reach origin before the startup timeout, continuing unverified",
			"timeout", timeout)
	}
	return false, ""
}

// Compare reports which side of localCommit/remoteCommit is newer; a pair GitHub
// cannot compare (e.g. an unpushed commit) is Unverified, not a verdict.
func (c *Client) Compare(ctx context.Context, localCommit, remoteCommit, repoPath string) CommitOrder {
	if localCommit == "" || localCommit == unknownCommit || remoteCommit == "" {
		return Unverified
	}

	opts := []httputil.Option{httputil.Header("Accept", githubMediaTypeJSON)}
	if token := ghauth.Token(); token != "" {
		opts = append(opts, httputil.BearerAuth(token))
	}
	compareURL := fmt.Sprintf("%s/compare/%s...%s", c.repoURL,
		url.PathEscape(localCommit), url.PathEscape(remoteCommit))
	body, status, err := httputil.Get(ctx, c.httpClient, compareURL, opts...)
	if err != nil {
		slog.Warn("VersionCheck: Could not compare local and remote commits", "status", status, "error", err)
		return Unverified
	}

	var response githubCompareResponse
	if err := json.Unmarshal(body, &response); err != nil {
		slog.Warn("VersionCheck: Could not parse the compare response", "error", err)
		return Unverified
	}
	switch response.Status {
	case githubStatusAhead:
		return RemoteAhead
	case githubStatusBehind:
		return LocalAhead
	case githubStatusDiverged:
		return Diverged
	case githubStatusIdentical:
		return Unverified
	}
	return Unverified
}

// fetchRemoteCommit makes one commits-API call; the bool says a usable SHA came back.
func (c *Client) fetchRemoteCommit(ctx context.Context, token string) (string, bool) {
	opts := []httputil.Option{httputil.Header("Accept", githubMediaTypeJSON)}
	if token != "" {
		opts = append(opts, httputil.BearerAuth(token))
	}
	commitsURL := fmt.Sprintf("%s/commits?path=%s&per_page=1", c.repoURL, url.QueryEscape(versionCheckPath))
	body, status, err := httputil.Get(ctx, c.httpClient, commitsURL, opts...)
	switch {
	case err != nil && status >= 500:
		slog.Warn("VersionCheck: GitHub server error, waiting and retrying...", "status", status)
		return "", false
	case err != nil:
		slog.Warn("VersionCheck: Failed to fetch commit", "status", status, "error", err)
		return "", false
	}
	return parseRemoteCommit(body)
}

// parseRemoteCommit reads the SHA of the List-commits response, always an array.
func parseRemoteCommit(body []byte) (string, bool) {
	var list []githubCommitItem
	if err := json.Unmarshal(body, &list); err == nil && len(list) > 0 && list[0].Sha != "" {
		return list[0].Sha, true
	}
	slog.Error("VersionCheck: Failed to parse GitHub response", "body", string(body))
	return "", false
}
