// Checks published releases and compares the current build.

package versioncheck

import (
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"log/slog"
	"net/http"
	"net/url"
	"path"
	"regexp"
	"strconv"
	"strings"
	"time"

	"github.com/actions-bot-builder/dotfiles/libs/go-common/ghauth"
	"github.com/actions-bot-builder/dotfiles/libs/go-common/httputil"
)

const (
	// ReleaseBranch is the branch whose builds may check for published updates.
	ReleaseBranch = "main"
	// DirtySuffix marks development builds from an uncommitted git tree.
	DirtySuffix = "-dirty"

	defaultGitHubRepoURL = "https://api.github.com/repos/actions-bot-builder/dotfiles"
	releaseManifestPath  = "release-components.json"
	githubMediaTypeJSON  = "application/vnd.github.v3+json"
	githubMediaTypeRaw   = "application/vnd.github.raw"

	// Bounds the startup check even when the caller passes a background context.
	defaultVerifyTimeout = 15 * time.Second
	// Spaces manifest retries inside that budget.
	defaultRetryDelay = 5 * time.Second
)

var (
	releaseVersionPattern   = regexp.MustCompile(`^v0\.0\.(0|[1-9][0-9]*)$`)
	releaseTagPattern       = regexp.MustCompile(`^[A-Za-z0-9][A-Za-z0-9._-]*$`)
	releaseComponentPattern = regexp.MustCompile(`^[a-z0-9][a-z0-9_-]*$`)
)

// Build describes the application build asking for an update check.
type Build struct {
	// Component is the release-components.json component id.
	Component string
	// Version is the v0.0.N release version stamped at build time.
	Version string
	// Commit is the stamped git commit; a "-dirty" suffix skips the check.
	Commit string
	// Branch is the stamped git branch; only main (or empty legacy stamps) runs.
	Branch string
	// Channel is the stamped build channel; development builds skip the check.
	Channel string
}

// Result describes the outcome of one startup update check.
type Result struct {
	// Checked is true when a published release manifest was read and compared.
	Checked bool
	// UpdateAvailable is true only when a newer release is published with assets.
	UpdateAvailable bool
	LocalVersion    string
	RemoteVersion   string
	ReleaseTag      string
	// Notice explains what was found, skipped, or why checking failed open.
	Notice string
}

// Client checks a Go app's build version against the public release manifest.
type Client struct {
	HTTPClient    *http.Client
	GitHubRepoURL string
	VerifyTimeout time.Duration
	RetryDelay    time.Duration
}

// NewClient returns a startup update-check client with bounded network calls.
func NewClient(httpClient *http.Client) *Client {
	if httpClient == nil {
		httpClient = &http.Client{Timeout: defaultVerifyTimeout}
	}
	return &Client{
		HTTPClient:    httpClient,
		GitHubRepoURL: defaultGitHubRepoURL,
		VerifyTimeout: defaultVerifyTimeout,
		RetryDelay:    defaultRetryDelay,
	}
}

type releaseManifest struct {
	SchemaVersion int                `json:"schema_version"`
	TagFormat     string             `json:"tag_format"`
	CPUTargets    map[string]any     `json:"cpu_targets"`
	Components    []releaseComponent `json:"components"`
}

type releaseComponent struct {
	ID             string                `json:"id"`
	Version        string                `json:"version"`
	Release        bool                  `json:"release"`
	Artifact       string                `json:"artifact"`
	Artifacts      []string              `json:"artifacts"`
	RuntimeAssets  []releaseRuntimeAsset `json:"runtime_assets"`
	PlasmoidBundle json.RawMessage       `json:"plasmoid_bundle"`
}

type releaseRuntimeAsset struct {
	Source  string `json:"source"`
	Install string `json:"install"`
	Archive bool   `json:"archive"`
}

type githubRelease struct {
	TagName string               `json:"tag_name"`
	Draft   bool                 `json:"draft"`
	Assets  []githubReleaseAsset `json:"assets"`
}

type githubReleaseAsset struct {
	Name  string `json:"name"`
	State string `json:"state"`
}

// Eligible reports whether build may check for a published update. Dirty,
// non-main, development-channel, and unstamped builds never contact GitHub.
func Eligible(build Build) (bool, string) {
	if strings.HasSuffix(strings.TrimSpace(build.Commit), DirtySuffix) {
		return false, "dirty checkout"
	}
	if branch := strings.TrimSpace(build.Branch); branch != "" && branch != ReleaseBranch {
		return false, "branch " + branch
	}
	if channel := strings.ToLower(strings.TrimSpace(build.Channel)); channel != "" && channel != "release" {
		return false, "build channel " + channel
	}
	if _, ok := parseReleaseVersion(build.Version); !ok {
		return false, "no release version stamped at build time"
	}
	if !releaseComponentPattern.MatchString(strings.TrimSpace(build.Component)) {
		return false, "no release component stamped at build time"
	}
	return true, ""
}

// Check compares build against the published release manifest, failing open
// when GitHub is unreachable or a release is not published yet. It does not
// show notifications or launch the installer.
func (c *Client) Check(ctx context.Context, build Build) Result {
	result := Result{LocalVersion: strings.TrimSpace(build.Version)}
	if ok, reason := Eligible(build); !ok {
		result.Notice = reason
		return result
	}
	if ctx == nil {
		ctx = context.Background()
	}
	httpClient := c.HTTPClient
	if httpClient == nil {
		httpClient = &http.Client{Timeout: defaultVerifyTimeout}
	}
	timeout := c.VerifyTimeout
	if timeout <= 0 {
		timeout = defaultVerifyTimeout
	}
	checkCtx, cancel := context.WithTimeout(ctx, timeout)
	defer cancel()

	token := authToken()
	retryDelay := c.RetryDelay
	if retryDelay <= 0 {
		retryDelay = defaultRetryDelay
	}

	var manifest releaseManifest
	fetched := false
	for checkCtx.Err() == nil {
		manifest, fetched = c.fetchManifest(checkCtx, httpClient, token)
		if fetched {
			break
		}
		if !sleepContext(checkCtx, retryDelay) {
			break
		}
	}
	if !fetched {
		if errors.Is(checkCtx.Err(), context.DeadlineExceeded) {
			slog.Warn("VersionCheck: Could not reach origin before the startup timeout, continuing unverified",
				"timeout", timeout)
		}
		result.Notice = "origin unreachable; continuing unverified"
		return result
	}

	component, ok := manifest.component(build.Component)
	if !ok {
		result.Notice = fmt.Sprintf("release manifest does not list %s", build.Component)
		return result
	}
	result.Checked = true
	result.RemoteVersion = component.Version

	localSequence, _ := parseReleaseVersion(build.Version)
	remoteSequence, _ := parseReleaseVersion(component.Version)
	if remoteSequence <= localSequence {
		result.Notice = fmt.Sprintf("%s %s is current (latest %s)",
			component.ID, build.Version, component.Version)
		return result
	}

	tag := expandReleaseTag(manifest.TagFormat, component.ID, component.Version)
	if tag == "" || tag == manifest.TagFormat || !releaseTagPattern.MatchString(tag) {
		result.Notice = "the app release manifest has an invalid tag format"
		return result
	}

	release, status, err := c.fetchRelease(checkCtx, httpClient, token, tag)
	if err != nil {
		switch status {
		case http.StatusNotFound:
			result.Notice = fmt.Sprintf("release %s is not published yet", tag)
		case 0:
			result.Notice = fmt.Sprintf("GitHub unreachable while checking %s: %v", tag, err)
		default:
			result.Notice = fmt.Sprintf("GitHub returned %d while checking %s", status, tag)
		}
		return result
	}
	if !releasePublished(release, tag, component, manifest) {
		result.Notice = fmt.Sprintf("release %s is not published with its assets yet", tag)
		return result
	}

	result.UpdateAvailable = true
	result.ReleaseTag = tag
	result.Notice = fmt.Sprintf("%s %s is available (installed %s)",
		component.ID, component.Version, build.Version)
	return result
}

func (c *Client) repoURL() string {
	repoURL := strings.TrimSpace(c.GitHubRepoURL)
	if repoURL == "" {
		repoURL = defaultGitHubRepoURL
	}
	return strings.TrimRight(repoURL, "/")
}

func (c *Client) getJSON(
	ctx context.Context, httpClient *http.Client, token, endpoint, accept string,
) ([]byte, int, error) {
	options := []httputil.Option{httputil.Header("Accept", accept)}
	if token != "" {
		options = append(options, httputil.BearerAuth(token))
	}
	return httputil.Get(ctx, httpClient, c.repoURL()+endpoint, options...)
}

func (c *Client) fetchManifest(
	ctx context.Context, httpClient *http.Client, token string,
) (releaseManifest, bool) {
	body, status, err := c.getJSON(ctx, httpClient, token, "/contents/"+releaseManifestPath, githubMediaTypeRaw)
	if err != nil {
		slog.Warn("VersionCheck: Failed to fetch release manifest", "status", status, "error", err)
		return releaseManifest{}, false
	}
	var manifest releaseManifest
	if err := json.Unmarshal(body, &manifest); err != nil {
		slog.Warn("VersionCheck: Could not parse the release manifest", "error", err)
		return releaseManifest{}, false
	}
	if err := validateReleaseManifest(manifest); err != nil {
		slog.Warn("VersionCheck: Invalid release manifest", "error", err)
		return releaseManifest{}, false
	}
	return manifest, true
}

func (c *Client) fetchRelease(
	ctx context.Context, httpClient *http.Client, token, tag string,
) (githubRelease, int, error) {
	body, status, err := c.getJSON(
		ctx, httpClient, token, "/releases/tags/"+url.PathEscape(tag), githubMediaTypeJSON,
	)
	if err != nil {
		return githubRelease{}, status, err
	}
	var release githubRelease
	if err := json.Unmarshal(body, &release); err != nil {
		return githubRelease{}, status, fmt.Errorf("could not parse release %s: %w", tag, err)
	}
	return release, status, nil
}

func authToken() string {
	token := ghauth.Token()
	if token == "" {
		slog.Debug("VersionCheck: GH_TOKEN not found in environment or private repo .env, continuing without auth")
	}
	return token
}

func parseReleaseVersion(value string) (int, bool) {
	match := releaseVersionPattern.FindStringSubmatch(strings.TrimSpace(value))
	if match == nil {
		return 0, false
	}
	sequence, err := strconv.Atoi(match[1])
	if err != nil {
		return 0, false
	}
	return sequence, true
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

func (manifest releaseManifest) component(id string) (releaseComponent, bool) {
	for _, component := range manifest.Components {
		if component.ID != id || !component.Release {
			continue
		}
		if _, ok := parseReleaseVersion(component.Version); !ok {
			return releaseComponent{}, false
		}
		return component, true
	}
	return releaseComponent{}, false
}

func validateReleaseManifest(manifest releaseManifest) error {
	if manifest.SchemaVersion != 1 {
		return fmt.Errorf("unsupported schema_version %d", manifest.SchemaVersion)
	}
	if strings.TrimSpace(manifest.TagFormat) == "" {
		return fmt.Errorf("missing tag_format")
	}
	if len(manifest.CPUTargets) == 0 {
		return fmt.Errorf("missing cpu_targets")
	}
	if len(manifest.Components) == 0 {
		return fmt.Errorf("missing components")
	}
	return nil
}

func (component releaseComponent) hasPlasmoidBundle() bool {
	value := strings.TrimSpace(string(component.PlasmoidBundle))
	return value != "" && value != "null"
}

func expectedReleaseAssetGroups(
	component releaseComponent, cpuTargets map[string]any,
) []map[string]struct{} {
	artifacts := component.Artifacts
	if len(artifacts) == 0 && component.Artifact != "" {
		artifacts = []string{component.Artifact}
	}
	groups := make([]map[string]struct{}, 0, len(cpuTargets))
	for cpu := range cpuTargets {
		expected := make(map[string]struct{})
		for _, artifact := range artifacts {
			name := path.Base(artifact)
			if name != "" {
				expected[fmt.Sprintf("%s-%s-%s", component.ID, cpu, name)] = struct{}{}
			}
		}
		for _, asset := range component.RuntimeAssets {
			var suffix string
			if asset.Archive {
				suffix = path.Base(asset.Source)
			} else {
				suffix = strings.ReplaceAll(asset.Install, "/", "-")
			}
			if suffix != "" {
				expected[fmt.Sprintf("%s-%s-runtime-%s", component.ID, cpu, suffix)] = struct{}{}
			}
		}
		if component.hasPlasmoidBundle() {
			expected[fmt.Sprintf("%s-%s-runtime-plasmoids.zip", component.ID, cpu)] = struct{}{}
		}
		if len(expected) > 0 {
			groups = append(groups, expected)
		}
	}
	return groups
}

func releasePublished(
	release githubRelease, tag string, component releaseComponent, manifest releaseManifest,
) bool {
	if release.TagName != tag || release.Draft {
		return false
	}
	groups := expectedReleaseAssetGroups(component, manifest.CPUTargets)
	if len(groups) == 0 {
		return false
	}
	uploaded := make(map[string]struct{})
	for _, asset := range release.Assets {
		state := asset.State
		if state == "" {
			state = "uploaded"
		}
		if state == "uploaded" && asset.Name != "" {
			uploaded[asset.Name] = struct{}{}
		}
	}
	for _, group := range groups {
		complete := true
		for name := range group {
			if _, ok := uploaded[name]; !ok {
				complete = false
				break
			}
		}
		if complete {
			return true
		}
	}
	return false
}

func sleepContext(ctx context.Context, delay time.Duration) bool {
	if delay <= 0 {
		delay = time.Millisecond
	}
	timer := time.NewTimer(delay)
	defer timer.Stop()
	select {
	case <-ctx.Done():
		return false
	case <-timer.C:
		return true
	}
}
