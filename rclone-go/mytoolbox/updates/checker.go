// Checks GitHub releases and package sources for updates.

package updates

import (
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"net/http"
	"net/url"
	"os"
	"os/exec"
	"regexp"
	"strings"
	"time"

	"github.com/actions-bot-builder/dotfiles/libs/go-common/ghauth"
	"github.com/actions-bot-builder/dotfiles/rclone-go/mytoolbox/config"
)

const (
	defaultGitHubAPIBase = "https://api.github.com"
	defaultPyPIBase      = "https://pypi.org"
	checkCommandTimeout  = 25 * time.Second
	maxPyPIResponseSize  = 4 << 20
)

// CheckResult holds the resolved installed and upstream version for one item.
type CheckResult struct {
	InstalledVersion string
	LatestVersion    string
	ReleaseURL       string
	Err              error
}

type checkFailure struct {
	permanent bool
	err       error
}

func (e *checkFailure) Error() string { return e.err.Error() }

func (e *checkFailure) Unwrap() error { return e.err }

func permanentCheckFailure(err error) error {
	if err == nil {
		return nil
	}
	return &checkFailure{permanent: true, err: err}
}

func isPermanentCheckFailure(err error) bool {
	var failure *checkFailure
	return errors.As(err, &failure) && failure.permanent
}

func commandUnavailable(err error, exitCode int) bool {
	return exitCode == 127 || errors.Is(err, exec.ErrNotFound)
}

func permanentHTTPStatus(statusCode int) bool {
	return statusCode >= http.StatusBadRequest && statusCode < http.StatusInternalServerError &&
		statusCode != http.StatusRequestTimeout && statusCode != http.StatusTooEarly &&
		statusCode != http.StatusTooManyRequests
}

type pkgUpdate struct {
	Installed string
	Latest    string
}

// Checker queries configured local and upstream release sources.
type Checker struct {
	httpClient *http.Client
	githubBase string
	pypiBase   string
	repoPath   string

	runCommand func(ctx context.Context, name string, args ...string) (string, int, error)
	runBash    func(ctx context.Context, script string) (string, int, error)
	readFile   func(path string) ([]byte, error)
}

func NewChecker(repoPath string, client *http.Client) *Checker {
	if client == nil {
		client = &http.Client{Timeout: 20 * time.Second}
	}
	return &Checker{
		httpClient: client,
		githubBase: defaultGitHubAPIBase,
		pypiBase:   defaultPyPIBase,
		repoPath:   repoPath,
		runCommand: defaultRunCommand,
		runBash:    defaultRunBash,
		readFile:   os.ReadFile,
	}
}

func defaultRunCommand(ctx context.Context, name string, args ...string) (string, int, error) {
	cmd := exec.CommandContext(ctx, name, args...)
	out, err := cmd.CombinedOutput()
	exitCode := 0
	if err != nil {
		var ee *exec.ExitError
		if errors.As(err, &ee) {
			exitCode = ee.ExitCode()
		} else {
			exitCode = -1
		}
	}
	return string(out), exitCode, err
}

func defaultRunBash(ctx context.Context, script string) (string, int, error) {
	return defaultRunCommand(ctx, "bash", "-c", script)
}

// CheckAll evaluates the configured items, batching package-manager queries once.
func (c *Checker) CheckAll(ctx context.Context, items []config.UpdateItem) map[string]CheckResult {
	results := make(map[string]CheckResult, len(items))

	var needPacman, needAUR, needUV bool
	for _, item := range items {
		switch item.Source {
		case config.UpdateSourcePacman:
			needPacman = true
		case config.UpdateSourceAUR:
			needAUR = true
		case config.UpdateSourcePyPI:
			if item.LocalCmd == "" && item.LocalFile == "" {
				needUV = true
			}
		}
	}

	var pacmanUpdates map[string]pkgUpdate
	var pacmanErr error
	if needPacman {
		pacmanUpdates, pacmanErr = c.queryCheckupdates(ctx)
	}

	var aurUpdates map[string]pkgUpdate
	var aurErr error
	if needAUR {
		aurUpdates, aurErr = c.queryAURUpdates(ctx)
	}

	var uvVersions map[string]string
	var uvErr error
	if needUV {
		uvVersions, uvErr = c.queryUVTools(ctx)
	}

	for _, item := range items {
		if ctx.Err() != nil {
			break
		}
		results[item.Name] = c.checkItem(ctx, item, pacmanUpdates, pacmanErr, aurUpdates, aurErr, uvVersions, uvErr)
	}
	return results
}

func (c *Checker) checkItem(
	ctx context.Context,
	item config.UpdateItem,
	pacmanUpdates map[string]pkgUpdate,
	pacmanErr error,
	aurUpdates map[string]pkgUpdate,
	aurErr error,
	uvVersions map[string]string,
	uvErr error,
) CheckResult {
	switch item.Source {
	case config.UpdateSourcePacman:
		if pacmanErr != nil {
			return CheckResult{Err: pacmanErr}
		}
		if upd, ok := pacmanUpdates[item.Package]; ok {
			return CheckResult{
				InstalledVersion: upd.Installed,
				LatestVersion:    upd.Latest,
				ReleaseURL:       "https://archlinux.org/packages/?q=" + url.QueryEscape(item.Package),
			}
		}
		installed, err := c.queryPacmanInstalled(ctx, item.Package)
		return CheckResult{
			InstalledVersion: installed,
			LatestVersion:    installed,
			Err:              err,
		}

	case config.UpdateSourceAUR:
		if aurErr != nil {
			return CheckResult{Err: aurErr}
		}
		if upd, ok := aurUpdates[item.Package]; ok {
			return CheckResult{
				InstalledVersion: upd.Installed,
				LatestVersion:    upd.Latest,
				ReleaseURL:       "https://aur.archlinux.org/packages/" + url.PathEscape(item.Package),
			}
		}
		installed, err := c.queryPacmanInstalled(ctx, item.Package)
		return CheckResult{
			InstalledVersion: installed,
			LatestVersion:    installed,
			Err:              err,
		}

	case config.UpdateSourceGitHubRelease:
		installed, err := c.detectLocalVersion(ctx, item)
		if err != nil {
			return CheckResult{Err: err}
		}
		latest, releaseURL, err := c.queryGitHubRelease(ctx, item)
		if err != nil {
			return CheckResult{InstalledVersion: installed, Err: err}
		}
		return CheckResult{
			InstalledVersion: installed,
			LatestVersion:    latest,
			ReleaseURL:       releaseURL,
		}

	case config.UpdateSourcePyPI:
		var installed string
		var err error
		if item.LocalCmd != "" || item.LocalFile != "" {
			installed, err = c.detectLocalVersion(ctx, item)
		} else {
			if uvErr != nil {
				return CheckResult{Err: uvErr}
			}
			installed = uvVersions[strings.ToLower(item.Package)]
			if installed == "" {
				return CheckResult{Err: permanentCheckFailure(fmt.Errorf("uv tool %q is not installed", item.Package))}
			}
		}
		if err != nil {
			return CheckResult{Err: err}
		}
		latest, releaseURL, err := c.queryPyPI(ctx, item.Package)
		if err != nil {
			return CheckResult{InstalledVersion: installed, Err: err}
		}
		return CheckResult{
			InstalledVersion: installed,
			LatestVersion:    latest,
			ReleaseURL:       releaseURL,
		}

	case config.UpdateSourceCommand:
		installed, err := c.detectLocalVersion(ctx, item)
		if err != nil {
			return CheckResult{Err: err}
		}
		latest, releaseURL, err := c.queryCommandVersion(ctx, item.CheckCmd)
		if err != nil {
			return CheckResult{InstalledVersion: installed, Err: err}
		}
		return CheckResult{
			InstalledVersion: installed,
			LatestVersion:    latest,
			ReleaseURL:       releaseURL,
		}

	default:
		return CheckResult{Err: permanentCheckFailure(fmt.Errorf("unsupported source %q", item.Source))}
	}
}

func (c *Checker) detectLocalVersion(ctx context.Context, item config.UpdateItem) (string, error) {
	var pattern *regexp.Regexp
	if item.LocalRegex != "" {
		var err error
		pattern, err = regexp.Compile(item.LocalRegex)
		if err != nil {
			return "", permanentCheckFailure(fmt.Errorf("compile local_regex: %w", err))
		}
	}

	if item.LocalFile != "" {
		data, err := c.readFile(item.LocalFile)
		if err != nil {
			return "", permanentCheckFailure(fmt.Errorf("read local_file %s: %w", item.LocalFile, err))
		}
		ver := extractVersionString(string(data), pattern)
		if ver == "" {
			return "", permanentCheckFailure(fmt.Errorf("no version found in %s", item.LocalFile))
		}
		return ver, nil
	}

	if item.LocalCmd != "" {
		cmdCtx, cancel := context.WithTimeout(ctx, checkCommandTimeout)
		defer cancel()
		out, exitCode, err := c.runBash(cmdCtx, item.LocalCmd)
		if err != nil && exitCode != 0 {
			failure := fmt.Errorf("local_cmd failed (exit %d): %s", exitCode, strings.TrimSpace(out))
			if cmdCtx.Err() != nil {
				return "", failure
			}
			return "", permanentCheckFailure(failure)
		}
		ver := extractVersionString(out, pattern)
		if ver == "" {
			return "", permanentCheckFailure(fmt.Errorf("local_cmd produced no matching version"))
		}
		return ver, nil
	}

	if item.Package != "" {
		return c.queryPacmanInstalled(ctx, item.Package)
	}
	return "", permanentCheckFailure(fmt.Errorf("no local version source configured for %q", item.Name))
}

func (c *Checker) queryPacmanInstalled(ctx context.Context, pkg string) (string, error) {
	cmdCtx, cancel := context.WithTimeout(ctx, checkCommandTimeout)
	defer cancel()
	out, exitCode, err := c.runCommand(cmdCtx, "pacman", "-Q", pkg)
	if err != nil || exitCode != 0 {
		failure := fmt.Errorf("pacman -Q %s: %s", pkg, strings.TrimSpace(out))
		if cmdCtx.Err() != nil {
			return "", failure
		}
		return "", permanentCheckFailure(failure)
	}
	fields := strings.Fields(out)
	if len(fields) < 2 {
		return "", permanentCheckFailure(fmt.Errorf("unexpected pacman -Q output for %s: %q", pkg, out))
	}
	return fields[1], nil
}

func (c *Checker) queryCheckupdates(ctx context.Context) (map[string]pkgUpdate, error) {
	cmdCtx, cancel := context.WithTimeout(ctx, checkCommandTimeout)
	defer cancel()
	out, exitCode, runErr := c.runCommand(cmdCtx, "checkupdates")
	// checkupdates exits 2 when there are 0 updates.
	if exitCode == 2 {
		return map[string]pkgUpdate{}, nil
	}
	if runErr != nil && exitCode != 0 {
		detail := strings.TrimSpace(out)
		if detail == "" {
			detail = runErr.Error()
		}
		failure := fmt.Errorf("checkupdates (exit %d): %s", exitCode, detail)
		if commandUnavailable(runErr, exitCode) {
			return nil, permanentCheckFailure(failure)
		}
		return nil, failure
	}
	return parseArchUpdateLines(out), nil
}

func (c *Checker) queryAURUpdates(ctx context.Context) (map[string]pkgUpdate, error) {
	cmdCtx, cancel := context.WithTimeout(ctx, checkCommandTimeout)
	defer cancel()
	out, exitCode, err := c.runCommand(cmdCtx, "yay", "-Qua")
	if err != nil && exitCode != 0 {
		if strings.TrimSpace(out) == "" {
			if commandUnavailable(err, exitCode) {
				return nil, permanentCheckFailure(fmt.Errorf("yay -Qua is unavailable: %w", err))
			}
			return map[string]pkgUpdate{}, nil
		}
		failure := fmt.Errorf("yay -Qua (exit %d): %s", exitCode, strings.TrimSpace(out))
		if commandUnavailable(err, exitCode) {
			return nil, permanentCheckFailure(failure)
		}
		return nil, failure
	}
	return parseArchUpdateLines(out), nil
}

func parseArchUpdateLines(out string) map[string]pkgUpdate {
	updates := make(map[string]pkgUpdate)
	for line := range strings.SplitSeq(out, "\n") {
		fields := strings.Fields(line)
		if len(fields) >= 4 && fields[2] == "->" {
			updates[fields[0]] = pkgUpdate{
				Installed: fields[1],
				Latest:    fields[3],
			}
		}
	}
	return updates
}

func (c *Checker) queryUVTools(ctx context.Context) (map[string]string, error) {
	cmdCtx, cancel := context.WithTimeout(ctx, checkCommandTimeout)
	defer cancel()
	out, exitCode, err := c.runCommand(cmdCtx, "uv", "tool", "list")
	if err != nil || exitCode != 0 {
		detail := strings.TrimSpace(out)
		if detail == "" && err != nil {
			detail = err.Error()
		}
		failure := fmt.Errorf("uv tool list (exit %d): %s", exitCode, detail)
		if commandUnavailable(err, exitCode) {
			return nil, permanentCheckFailure(failure)
		}
		return nil, failure
	}
	tools := make(map[string]string)
	for line := range strings.SplitSeq(out, "\n") {
		if strings.HasPrefix(line, "-") || strings.HasPrefix(line, " ") {
			continue
		}
		fields := strings.Fields(line)
		if len(fields) >= 2 {
			tools[strings.ToLower(fields[0])] = normalizeVersionText(fields[1])
		}
	}
	return tools, nil
}

type githubRelease struct {
	TagName    string `json:"tag_name"`
	HTMLURL    string `json:"html_url"`
	Prerelease bool   `json:"prerelease"`
	Draft      bool   `json:"draft"`
}

func (c *Checker) queryGitHubRelease(ctx context.Context, item config.UpdateItem) (version, releaseURL string, err error) {
	base := strings.TrimRight(c.githubBase, "/")
	endpoint := fmt.Sprintf("%s/repos/%s/releases/latest", base, item.Repo)
	if item.IncludePrerelease {
		endpoint = fmt.Sprintf("%s/repos/%s/releases?per_page=10", base, item.Repo)
	}

	req, err := http.NewRequestWithContext(ctx, http.MethodGet, endpoint, http.NoBody)
	if err != nil {
		return "", "", permanentCheckFailure(err)
	}
	req.Header.Set("Accept", "application/vnd.github+json")
	req.Header.Set("User-Agent", "mytoolbox-updates")
	if token := ghauth.Token(); token != "" {
		req.Header.Set("Authorization", "Bearer "+token)
	}

	resp, err := c.httpClient.Do(req)
	if err != nil {
		return "", "", err
	}
	defer func() { _ = resp.Body.Close() }()

	body, err := io.ReadAll(io.LimitReader(resp.Body, 1<<20))
	if err != nil {
		return "", "", err
	}

	if resp.StatusCode < 200 || resp.StatusCode >= 300 {
		failure := fmt.Errorf("github %s: HTTP %d: %s", item.Repo, resp.StatusCode, strings.TrimSpace(string(body)))
		githubRateLimit := resp.StatusCode == http.StatusForbidden &&
			(resp.Header.Get("X-RateLimit-Remaining") == "0" || resp.Header.Get("Retry-After") != "")
		if permanentHTTPStatus(resp.StatusCode) && !githubRateLimit {
			failure = permanentCheckFailure(failure)
		}
		return "", "", failure
	}

	var tag, htmlURL string
	if item.IncludePrerelease {
		var releases []githubRelease
		if err := json.Unmarshal(body, &releases); err != nil {
			return "", "", permanentCheckFailure(fmt.Errorf("github %s: invalid release response: %w", item.Repo, err))
		}
		for _, rel := range releases {
			if rel.Draft {
				continue
			}
			tag = rel.TagName
			htmlURL = rel.HTMLURL
			break
		}
	} else {
		var rel githubRelease
		if err := json.Unmarshal(body, &rel); err != nil {
			return "", "", permanentCheckFailure(fmt.Errorf("github %s: invalid release response: %w", item.Repo, err))
		}
		tag = rel.TagName
		htmlURL = rel.HTMLURL
	}

	ver := normalizeVersionText(tag)
	if ver == "" {
		return "", "", permanentCheckFailure(fmt.Errorf("github %s: empty release tag", item.Repo))
	}

	return ver, htmlURL, nil
}

type pypiResponse struct {
	Info struct {
		Version    string `json:"version"`
		ProjectURL string `json:"project_url"`
		ReleaseURL string `json:"release_url"`
	} `json:"info"`
}

func (c *Checker) queryPyPI(ctx context.Context, pkg string) (version, releaseURL string, err error) {
	base := strings.TrimRight(c.pypiBase, "/")
	endpoint := fmt.Sprintf("%s/pypi/%s/json", base, url.PathEscape(pkg))

	req, err := http.NewRequestWithContext(ctx, http.MethodGet, endpoint, http.NoBody)
	if err != nil {
		return "", "", permanentCheckFailure(err)
	}
	req.Header.Set("Accept", "application/json")
	req.Header.Set("User-Agent", "mytoolbox-updates")

	resp, err := c.httpClient.Do(req)
	if err != nil {
		return "", "", err
	}
	defer func() { _ = resp.Body.Close() }()

	body, err := io.ReadAll(io.LimitReader(resp.Body, maxPyPIResponseSize+1))
	if err != nil {
		return "", "", err
	}
	if len(body) > maxPyPIResponseSize {
		return "", "", permanentCheckFailure(fmt.Errorf("pypi %s: response exceeds %d-byte limit", pkg, maxPyPIResponseSize))
	}
	if resp.StatusCode < 200 || resp.StatusCode >= 300 {
		failure := fmt.Errorf("pypi %s: HTTP %d", pkg, resp.StatusCode)
		if permanentHTTPStatus(resp.StatusCode) {
			failure = permanentCheckFailure(failure)
		}
		return "", "", failure
	}

	var parsed pypiResponse
	if err := json.Unmarshal(body, &parsed); err != nil {
		return "", "", permanentCheckFailure(fmt.Errorf("pypi %s: invalid response: %w", pkg, err))
	}
	ver := normalizeVersionText(parsed.Info.Version)
	if ver == "" {
		return "", "", permanentCheckFailure(fmt.Errorf("pypi %s: empty version", pkg))
	}
	link := parsed.Info.ReleaseURL
	if link == "" {
		link = parsed.Info.ProjectURL
	}
	return ver, link, nil
}

func (c *Checker) queryCommandVersion(ctx context.Context, checkCmd string) (version, releaseURL string, err error) {
	cmdCtx, cancel := context.WithTimeout(ctx, checkCommandTimeout)
	defer cancel()
	out, exitCode, err := c.runBash(cmdCtx, checkCmd)
	if err != nil || exitCode != 0 {
		failure := fmt.Errorf("check_cmd failed (exit %d): %s", exitCode, strings.TrimSpace(out))
		if commandUnavailable(err, exitCode) {
			failure = permanentCheckFailure(failure)
		}
		return "", "", failure
	}

	trimmed := strings.TrimSpace(out)
	var payload struct {
		Version string `json:"version"`
		URL     string `json:"url"`
	}
	if strings.HasPrefix(trimmed, "{") {
		if err := json.Unmarshal([]byte(trimmed), &payload); err != nil {
			return "", "", permanentCheckFailure(fmt.Errorf("check_cmd returned invalid JSON: %w", err))
		}
		ver := normalizeVersionText(payload.Version)
		if ver == "" {
			return "", "", permanentCheckFailure(fmt.Errorf("check_cmd JSON missing version"))
		}
		return ver, payload.URL, nil
	}

	ver := extractVersionString(trimmed, nil)
	if ver == "" {
		return "", "", permanentCheckFailure(fmt.Errorf("check_cmd produced empty output"))
	}
	return ver, "", nil
}
