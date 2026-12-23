// Published release manifest contract and version ordering.

package version

import (
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"log/slog"
	"net/http"
	"net/url"
	"os"
	"os/exec"
	"path/filepath"
	"regexp"
	"strings"
	"time"

	"github.com/actions-bot-builder/dotfiles/libs/go-common/ghauth"
	"github.com/actions-bot-builder/dotfiles/libs/go-common/httputil"
)

// ContractRevisionPath is the published contract path in the standalone app
// repository. Legacy nested checkouts retain an apps/ prefix on disk.
const ContractRevisionPath = "watchlistd/contract.revision"

const (
	contractFetchTimeout = 5 * time.Second
	unstampedRevision    = "unknown"
	releaseManifestPath  = "release-components.json"
	releaseComponentID   = "watchlistd"
	gitHubJSONMediaType  = "application/vnd.github+json"
)

var (
	releaseVersionPattern = regexp.MustCompile(`^v0\.0\.(0|[1-9][0-9]*)$`)
	releaseTagPattern     = regexp.MustCompile(`^[A-Za-z0-9][A-Za-z0-9._-]*$`)
)

type releaseManifest struct {
	SchemaVersion int                `json:"schema_version"`
	TagFormat     string             `json:"tag_format"`
	Components    []releaseComponent `json:"components"`
}

type releaseComponent struct {
	ID      string `json:"id"`
	Version string `json:"version"`
	Release bool   `json:"release"`
}

type publishedRelease struct {
	TagName string `json:"tag_name"`
	Draft   bool   `json:"draft"`
	Assets  []struct {
		Name  string `json:"name"`
		State string `json:"state"`
	} `json:"assets"`
}

// commitOrder is GitHub's compare status for the build's commit against origin.
type commitOrder string

const (
	commitOrderUnknown     commitOrder = "unknown"
	commitOrderOriginAhead commitOrder = "ahead"
	commitOrderBuildAhead  commitOrder = "behind"
	commitOrderDiverged    commitOrder = "diverged"
	commitOrderIdentical   commitOrder = "identical"
)

// IsStampedRevision reports whether a contract revision comes from a stamped build.
func IsStampedRevision(revision string) bool {
	trimmed := strings.TrimSpace(revision)
	return trimmed != "" && trimmed != unstampedRevision
}

// VerifyWatchlistContract refuses to serve when the checkout or an origin that
// is ahead of this build has a different published revision. The contract
// repository API URL comes from watchlist.contract_repo_url, or is derived from
// the selected checkout's GitHub origin remote. A missing or unreachable marker
// or repository fails open.
func VerifyWatchlistContract(ctx context.Context, repoPath, contractRepoURL string) error {
	apiURL := resolveContractRepoURL(ctx, contractRepoURL, repoPath)
	return verifyContract(ctx, http.DefaultClient, apiURL, CheckoutDir, repoPath, ContractRevision, GitCommit, GitBranch)
}

// resolveContractRepoURL uses the explicit setting when configured, otherwise
// derives the GitHub API URL from the checkout's origin remote. An empty result
// skips the origin comparison instead of comparing against another repository.
func resolveContractRepoURL(ctx context.Context, configured, repoPath string) string {
	if trimmed := strings.TrimSpace(configured); trimmed != "" {
		return trimmed
	}
	if strings.TrimSpace(repoPath) == "" {
		return ""
	}
	commandCtx, cancel := context.WithTimeout(ctx, contractFetchTimeout)
	defer cancel()
	output, err := exec.CommandContext(commandCtx, "git", "-C", repoPath, "config", "--get", "remote.origin.url").Output()
	if err != nil {
		return ""
	}
	return contractAPIURLFromRemote(string(output))
}

// contractAPIURLFromRemote maps a GitHub remote (SSH, git:// or HTTPS) to its
// REST API repository URL. Non-GitHub remotes return "".
func contractAPIURLFromRemote(remote string) string {
	remote = strings.TrimSpace(remote)
	if remote == "" {
		return ""
	}
	var path string
	if rest, ok := strings.CutPrefix(remote, "git@github.com:"); ok {
		path = rest
	} else {
		parsed, err := url.Parse(remote)
		if err != nil {
			return ""
		}
		host := strings.ToLower(parsed.Hostname())
		if host != "github.com" && host != "www.github.com" {
			return ""
		}
		path = strings.TrimPrefix(parsed.Path, "/")
	}
	path = strings.TrimSuffix(strings.TrimSuffix(strings.TrimSuffix(path, "/"), ".git"), "/")
	parts := strings.Split(path, "/")
	if len(parts) != 2 || parts[0] == "" || parts[1] == "" {
		return ""
	}
	return "https://api.github.com/repos/" + parts[0] + "/" + parts[1]
}

func verifyContract(ctx context.Context, client *http.Client, apiURL, checkout, repoPath, revision, commit, branch string) error {
	if reason := checkoutContractRevisionMismatch(checkout, revision); reason != "" {
		return errors.New(reason)
	}
	if strings.HasSuffix(commit, "-dirty") || (branch != "" && branch != "main") {
		return nil
	}
	if strings.TrimSpace(apiURL) == "" {
		slog.Warn("VersionCheck: no contract repository configured or derived from the checkout; skipping origin contract check")
		return nil
	}
	if reason := originContractRevisionMismatch(ctx, client, apiURL, repoPath, revision, commit); reason != "" {
		return errors.New(reason)
	}
	return nil
}

func checkoutContractRevisionMismatch(repoPath, compiled string) string {
	compiled = strings.TrimSpace(compiled)
	if !IsStampedRevision(compiled) {
		return ""
	}

	if checkout, ok := readCheckoutContractRevision(repoPath); ok && checkout != compiled {
		return fmt.Sprintf(
			"The dotfiles checkout publishes contract %s but this daemon was built for %s. Rebuild with `make install-watchlistd`.",
			truncate(checkout, shortRevisionLength), truncate(compiled, shortRevisionLength))
	}
	return ""
}

func originContractRevisionMismatch(ctx context.Context, client *http.Client, apiURL, repoPath, compiled, commit string) string {
	compiled = strings.TrimSpace(compiled)
	if !IsStampedRevision(compiled) {
		// An unstamped build (go test, plain go build) must not block every run.
		return ""
	}
	ref, ok := publishedReleaseRef(ctx, client, apiURL)
	if !ok {
		slog.Info("VersionCheck: no published watchlistd release available; skipping origin contract check")
		return ""
	}
	published, ok := fetchPublishedContractRevision(ctx, client, apiURL, repoPath, ref)
	if !ok || published == compiled {
		return ""
	}

	if commit == "" || commit == unstampedRevision {
		// A stamp from before the commit was recorded: nothing to ask about, so
		// keep the conservative revision comparison.
		return fmt.Sprintf(
			"release %s publishes contract %s but this daemon was built for %s. Update it with the CommonUI Apps Installer or pull the latest dotfiles commit and rebuild with `make install-watchlistd`.",
			ref, truncate(published, shortRevisionLength), truncate(compiled, shortRevisionLength))
	}

	// A different revision alone does not mean the published release is newer:
	// this daemon may simply have commits the release does not. Only a positive
	// "release is ahead" (or diverged) blocks; an unpushed commit or an
	// unanswered probe is not evidence of newer content.
	switch compareBuildWithOrigin(ctx, client, apiURL, repoPath, commit, ref) {
	case commitOrderOriginAhead, commitOrderDiverged:
		return fmt.Sprintf(
			"release %s publishes contract %s but this daemon was built for %s. Update it with the CommonUI Apps Installer or pull the latest dotfiles commit and rebuild with `make install-watchlistd`.",
			ref, truncate(published, shortRevisionLength), truncate(compiled, shortRevisionLength))
	default:
		slog.Info("VersionCheck: release contract differs but the release is not ahead of this build; continuing",
			"release", ref, "contract", truncate(published, shortRevisionLength),
			"build", truncate(compiled, shortRevisionLength))
		return ""
	}
}

// publishedReleaseRef resolves the latest published watchlistd release tag from
// the public release manifest, so unreleased main commits cannot disable an
// installed release.
func publishedReleaseRef(ctx context.Context, client *http.Client, apiURL string) (string, bool) {
	manifest, ok := fetchReleaseManifest(ctx, client, apiURL)
	if !ok {
		return "", false
	}
	var component releaseComponent
	found := false
	for _, candidate := range manifest.Components {
		if candidate.ID == releaseComponentID && candidate.Release {
			component = candidate
			found = true
			break
		}
	}
	if !found || !releaseVersionPattern.MatchString(component.Version) {
		slog.Warn("VersionCheck: published release manifest has no valid release for watchlistd")
		return "", false
	}
	tag := expandReleaseTag(manifest.TagFormat, component.ID, component.Version)
	if tag == "" || tag == manifest.TagFormat || !releaseTagPattern.MatchString(tag) {
		slog.Warn("VersionCheck: published release manifest has an invalid tag format")
		return "", false
	}
	if !releaseTagAvailable(ctx, client, apiURL, tag) {
		return "", false
	}
	return tag, true
}

func fetchReleaseManifest(ctx context.Context, client *http.Client, apiURL string) (releaseManifest, bool) {
	ctx, cancel := context.WithTimeout(ctx, contractFetchTimeout)
	defer cancel()

	opts := []httputil.Option{
		httputil.Header("Accept", "application/vnd.github.raw"),
		httputil.Header("X-GitHub-Api-Version", "2022-11-28"),
	}
	if token := ghauth.Token(); token != "" {
		opts = append(opts, httputil.BearerAuth(token))
	}
	body, status, err := httputil.Get(ctx, client, apiURL+"/contents/"+releaseManifestPath, opts...)
	if err != nil {
		slog.Warn("VersionCheck: could not read the published release manifest",
			"status", status, "error", err)
		return releaseManifest{}, false
	}
	var manifest releaseManifest
	if err := json.Unmarshal(body, &manifest); err != nil {
		slog.Warn("VersionCheck: published release manifest is invalid", "error", err)
		return releaseManifest{}, false
	}
	if manifest.SchemaVersion != 1 || strings.TrimSpace(manifest.TagFormat) == "" ||
		len(manifest.Components) == 0 {
		slog.Warn("VersionCheck: published release manifest has an unexpected shape")
		return releaseManifest{}, false
	}
	return manifest, true
}

func releaseTagAvailable(ctx context.Context, client *http.Client, apiURL, tag string) bool {
	ctx, cancel := context.WithTimeout(ctx, contractFetchTimeout)
	defer cancel()

	opts := []httputil.Option{
		httputil.Header("Accept", gitHubJSONMediaType),
		httputil.Header("X-GitHub-Api-Version", "2022-11-28"),
	}
	if token := ghauth.Token(); token != "" {
		opts = append(opts, httputil.BearerAuth(token))
	}
	endpoint := apiURL + "/releases/tags/" + url.PathEscape(tag)
	body, status, err := httputil.Get(ctx, client, endpoint, opts...)
	if err != nil {
		slog.Warn("VersionCheck: could not check the published watchlistd release",
			"tag", tag, "status", status, "error", err)
		return false
	}
	var release publishedRelease
	if err := json.Unmarshal(body, &release); err != nil {
		slog.Warn("VersionCheck: published watchlistd release is invalid", "tag", tag, "error", err)
		return false
	}
	if release.Draft || release.TagName != tag {
		slog.Info("VersionCheck: watchlistd release is not published yet", "tag", tag)
		return false
	}
	for _, asset := range release.Assets {
		state := asset.State
		if state == "" {
			state = "uploaded"
		}
		if asset.Name != "" && state == "uploaded" {
			return true
		}
	}
	slog.Info("VersionCheck: watchlistd release has no uploaded assets yet", "tag", tag)
	return false
}

func expandReleaseTag(format, component, version string) string {
	var expanded strings.Builder
	for index := 0; index < len(format); {
		character := format[index]
		if character == '{' {
			if index+1 < len(format) && format[index+1] == '{' {
				expanded.WriteByte('{')
				index += 2
				continue
			}
			end := strings.IndexByte(format[index+1:], '}')
			if end < 0 {
				return ""
			}
			field := format[index+1 : index+1+end]
			switch field {
			case "component":
				expanded.WriteString(component)
			case "version":
				expanded.WriteString(version)
			case "sequence":
				expanded.WriteString(strings.TrimPrefix(version, "v0.0."))
			default:
				return ""
			}
			index += end + 2
			continue
		}
		if character == '}' {
			if index+1 < len(format) && format[index+1] == '}' {
				expanded.WriteByte('}')
				index += 2
				continue
			}
			return ""
		}
		expanded.WriteByte(character)
		index++
	}
	return expanded.String()
}

// compareBuildWithOrigin asks GitHub how the build's commit relates to ref.
// Unknown covers an unpushed commit, an unreachable origin, and a malformed
// response; none of those is evidence that origin holds newer work.
func compareBuildWithOrigin(ctx context.Context, client *http.Client, apiURL, repoPath, commit, ref string) commitOrder {
	if commit == "" || commit == unstampedRevision || ref == "" {
		return commitOrderUnknown
	}
	ctx, cancel := context.WithTimeout(ctx, contractFetchTimeout)
	defer cancel()

	opts := []httputil.Option{httputil.Header("Accept", "application/vnd.github+json")}
	if token := ghauth.Token(); token != "" {
		opts = append(opts, httputil.BearerAuth(token))
	}
	compareURL := fmt.Sprintf("%s/compare/%s...%s", apiURL,
		url.PathEscape(commit), url.PathEscape(ref))
	var response struct {
		Status string `json:"status"`
	}
	status, err := httputil.GetJSON(ctx, client, compareURL, &response, opts...)
	if err != nil {
		slog.Warn("VersionCheck: could not compare the build with origin",
			"status", status, "error", err)
		return commitOrderUnknown
	}
	switch commitOrder(response.Status) {
	case commitOrderOriginAhead, commitOrderBuildAhead, commitOrderDiverged, commitOrderIdentical:
		return commitOrder(response.Status)
	default:
		return commitOrderUnknown
	}
}

func readCheckoutContractRevision(repoPath string) (string, bool) {
	if repoPath == "" {
		return "", false
	}
	data, err := os.ReadFile(filepath.Join(repoPath, contractRevisionPath(repoPath)))
	if err != nil {
		return "", false
	}
	revision := strings.TrimSpace(string(data))
	return revision, revision != ""
}

func contractRevisionPath(repoPath string) string {
	paths := []string{
		ContractRevisionPath,
		filepath.Join("apps", filepath.FromSlash(ContractRevisionPath)),
	}
	for _, path := range paths {
		if info, err := os.Stat(filepath.Join(repoPath, path)); err == nil && !info.IsDir() {
			return filepath.ToSlash(path)
		}
	}
	return ContractRevisionPath
}

// fetchPublishedContractRevision reads the revision at ref through the contents
// API. The raw media type makes the response the file itself.
func fetchPublishedContractRevision(ctx context.Context, client *http.Client, apiURL, repoPath, ref string) (string, bool) {
	ctx, cancel := context.WithTimeout(ctx, contractFetchTimeout)
	defer cancel()

	opts := []httputil.Option{
		httputil.Header("Accept", "application/vnd.github.raw"),
		httputil.Header("X-GitHub-Api-Version", "2022-11-28"),
	}
	if token := ghauth.Token(); token != "" {
		opts = append(opts, httputil.BearerAuth(token))
	}
	contentsURL := fmt.Sprintf("%s/contents/%s?ref=%s",
		apiURL, contractRevisionPath(repoPath), url.QueryEscape(ref))
	body, status, err := httputil.Get(ctx, client, contentsURL, opts...)
	if err != nil {
		slog.Warn("VersionCheck: could not read the published contract revision",
			"status", status, "error", err)
		return "", false
	}

	revision := strings.TrimSpace(string(body))
	// A JSON envelope means the media type was ignored; comparing it would block
	// every client over a transport detail.
	if revision == "" || strings.ContainsAny(revision, "{}\"\n") {
		slog.Warn("VersionCheck: published contract revision has an unexpected shape",
			"body", truncate(revision, logBodyLimit))
		return "", false
	}
	return revision, true
}

// Revision and body widths shown in messages, so two truncation callers cannot
// drift apart.
const (
	shortRevisionLength = 19
	logBodyLimit        = 120
)

// truncate shortens a value for display; the ellipsis marks that it was cut.
func truncate(value string, limit int) string {
	if len(value) <= limit {
		return value
	}
	return value[:limit] + "..."
}
