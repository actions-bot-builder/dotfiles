package versioncheck

import (
	"context"
	"fmt"
	"io"
	"net/http"
	"net/http/httptest"
	"os"
	"path/filepath"
	"strings"
	"sync"
	"testing"
	"time"
)

const (
	testComponent    = "mytoolbox"
	testLocalVersion = "v0.0.11"
	testNewVersion   = "v0.0.12"
)

type stubResponse struct {
	status int
	body   string
}

type requestLog struct {
	mu    sync.Mutex
	paths []string
	auths []string
}

func (l *requestLog) add(r *http.Request) {
	l.mu.Lock()
	defer l.mu.Unlock()
	l.paths = append(l.paths, r.URL.Path)
	l.auths = append(l.auths, r.Header.Get("Authorization"))
}

func (l *requestLog) snapshot() []string {
	l.mu.Lock()
	defer l.mu.Unlock()
	return append([]string(nil), l.paths...)
}

func manifestBody(version string) string {
	return fmt.Sprintf(
		`{"schema_version":1,"tag_format":"{component}-v0.0.{sequence}","cpu_targets":{"native":{}},"components":[{"id":%q,"version":%q,"release":true,"artifact":"{app}/%s"}]}`,
		testComponent, version, testComponent,
	)
}

func releaseBody(tag string, draft bool, assets ...string) string {
	encodedAssets := make([]string, 0, len(assets))
	for _, name := range assets {
		encodedAssets = append(encodedAssets, fmt.Sprintf(`{"name":%q,"state":"uploaded"}`, name))
	}
	return fmt.Sprintf(`{"tag_name":%q,"draft":%t,"assets":[%s]}`,
		tag, draft, strings.Join(encodedAssets, ","))
}

func serveReleaseStub(
	t *testing.T, manifest stubResponse, release stubResponse,
) (*httptest.Server, *requestLog) {
	t.Helper()
	t.Setenv("GH_TOKEN", "test-token")
	t.Setenv("GITHUB_TOKEN", "")
	requests := &requestLog{}
	server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		requests.add(r)
		var response stubResponse
		switch {
		case r.URL.Path == "/contents/"+releaseManifestPath:
			response = manifest
		case strings.HasPrefix(r.URL.Path, "/releases/tags/"):
			response = release
		default:
			http.NotFound(w, r)
			return
		}
		if response.status == 0 {
			response.status = http.StatusOK
		}
		w.WriteHeader(response.status)
		_, _ = io.WriteString(w, response.body)
	}))
	t.Cleanup(server.Close)
	return server, requests
}

func newTestClient(server *httptest.Server) *Client {
	client := NewClient(server.Client())
	client.GitHubRepoURL = server.URL
	client.RetryDelay = time.Millisecond
	return client
}

func testBuild() Build {
	return Build{
		Component: testComponent,
		Version:   testLocalVersion,
		Commit:    "local-commit",
		Branch:    ReleaseBranch,
		Channel:   "release",
	}
}

func TestCheckReportsPublishedUpdate(t *testing.T) {
	const tag = "mytoolbox-v0.0.12"
	server, requests := serveReleaseStub(t,
		stubResponse{body: manifestBody(testNewVersion)},
		stubResponse{body: releaseBody(tag, false, "mytoolbox-native-mytoolbox")})

	result := newTestClient(server).Check(context.Background(), testBuild())

	if !result.Checked || !result.UpdateAvailable {
		t.Fatalf("result = %+v, want checked update available", result)
	}
	if result.LocalVersion != testLocalVersion || result.RemoteVersion != testNewVersion {
		t.Fatalf("versions = %q/%q, want %q/%q", result.LocalVersion, result.RemoteVersion, testLocalVersion, testNewVersion)
	}
	if result.ReleaseTag != tag {
		t.Fatalf("release tag = %q, want %q", result.ReleaseTag, tag)
	}
	if !strings.Contains(result.Notice, testLocalVersion) || !strings.Contains(result.Notice, testNewVersion) {
		t.Fatalf("notice = %q, want both versions", result.Notice)
	}
	paths := requests.snapshot()
	if len(paths) != 2 || paths[0] != "/contents/"+releaseManifestPath || paths[1] != "/releases/tags/"+tag {
		t.Fatalf("request paths = %v, want manifest then release", paths)
	}
	if requests.auths[0] != "Bearer test-token" {
		t.Fatalf("manifest auth header = %q", requests.auths[0])
	}
}

func TestCheckCurrentVersionDoesNotFetchRelease(t *testing.T) {
	server, requests := serveReleaseStub(t,
		stubResponse{body: manifestBody(testLocalVersion)}, stubResponse{status: http.StatusNotFound})

	result := newTestClient(server).Check(context.Background(), testBuild())

	if !result.Checked || result.UpdateAvailable {
		t.Fatalf("result = %+v, want checked current", result)
	}
	if result.RemoteVersion != testLocalVersion {
		t.Fatalf("remote version = %q, want %q", result.RemoteVersion, testLocalVersion)
	}
	if !strings.Contains(result.Notice, "current") {
		t.Fatalf("notice = %q, want current", result.Notice)
	}
	if got := len(requests.snapshot()); got != 1 {
		t.Fatalf("request count = %d, want 1", got)
	}
}

func TestCheckLocalVersionNewerDoesNotFetchRelease(t *testing.T) {
	server, requests := serveReleaseStub(t,
		stubResponse{body: manifestBody(testLocalVersion)}, stubResponse{status: http.StatusNotFound})
	build := testBuild()
	build.Version = testNewVersion

	result := newTestClient(server).Check(context.Background(), build)

	if !result.Checked || result.UpdateAvailable {
		t.Fatalf("result = %+v, want checked local-ahead", result)
	}
	if got := len(requests.snapshot()); got != 1 {
		t.Fatalf("request count = %d, want 1 (manifest only)", got)
	}
}

func TestCheckDoesNotOfferUnpublishedRelease(t *testing.T) {
	const tag = "mytoolbox-v0.0.12"
	tests := []struct {
		name    string
		release stubResponse
	}{
		{
			name:    "missing release",
			release: stubResponse{status: http.StatusNotFound},
		},
		{
			name:    "draft",
			release: stubResponse{body: releaseBody(tag, true, "mytoolbox-native-mytoolbox")},
		},
		{
			name:    "missing assets",
			release: stubResponse{body: releaseBody(tag, false)},
		},
		{
			name:    "wrong tag",
			release: stubResponse{body: releaseBody("mytoolbox-v0.0.11", false, "mytoolbox-native-mytoolbox")},
		},
	}
	for _, test := range tests {
		t.Run(test.name, func(t *testing.T) {
			server, _ := serveReleaseStub(t,
				stubResponse{body: manifestBody(testNewVersion)}, test.release)

			result := newTestClient(server).Check(context.Background(), testBuild())

			if !result.Checked || result.UpdateAvailable {
				t.Fatalf("result = %+v, want checked without update", result)
			}
			if !strings.Contains(result.Notice, "not published") {
				t.Fatalf("notice = %q, want not published", result.Notice)
			}
		})
	}
}

func TestCheckReleaseLookupFailureFailsOpen(t *testing.T) {
	server, _ := serveReleaseStub(t,
		stubResponse{body: manifestBody(testNewVersion)},
		stubResponse{status: http.StatusInternalServerError})

	result := newTestClient(server).Check(context.Background(), testBuild())

	if result.UpdateAvailable {
		t.Fatalf("result = %+v, want no update on lookup failure", result)
	}
	if !strings.Contains(result.Notice, "500") {
		t.Fatalf("notice = %q, want HTTP 500", result.Notice)
	}
}

func TestCheckRetriesManifestErrors(t *testing.T) {
	t.Setenv("GH_TOKEN", "")
	t.Setenv("GITHUB_TOKEN", "")
	requests := 0
	server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		requests++
		if requests < 3 {
			w.WriteHeader(http.StatusInternalServerError)
			return
		}
		_, _ = io.WriteString(w, manifestBody(testLocalVersion))
	}))
	t.Cleanup(server.Close)
	client := newTestClient(server)
	client.VerifyTimeout = time.Second
	client.RetryDelay = time.Millisecond

	result := client.Check(context.Background(), testBuild())

	if !result.Checked || result.UpdateAvailable {
		t.Fatalf("result = %+v, want checked current after retries", result)
	}
	if requests != 3 {
		t.Fatalf("requests = %d, want 3", requests)
	}
}

func TestCheckMalformedManifestFailsOpenAndBoundsRetries(t *testing.T) {
	t.Setenv("GH_TOKEN", "")
	t.Setenv("GITHUB_TOKEN", "")
	server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		_, _ = io.WriteString(w, `{"schema_version":2}`)
	}))
	t.Cleanup(server.Close)
	client := newTestClient(server)
	client.VerifyTimeout = 30 * time.Millisecond
	client.RetryDelay = 5 * time.Millisecond

	result := client.Check(context.Background(), testBuild())

	if result.Checked || result.UpdateAvailable {
		t.Fatalf("result = %+v, want unverified malformed manifest", result)
	}
	if !strings.Contains(result.Notice, "unverified") {
		t.Fatalf("notice = %q, want unverified", result.Notice)
	}
}

func TestCheckHonorsCallerCancellation(t *testing.T) {
	t.Setenv("GH_TOKEN", "")
	t.Setenv("GITHUB_TOKEN", "")
	server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		w.WriteHeader(http.StatusInternalServerError)
	}))
	t.Cleanup(server.Close)
	client := newTestClient(server)
	client.VerifyTimeout = time.Hour

	ctx, cancel := context.WithCancel(context.Background())
	cancel()
	result := client.Check(ctx, testBuild())

	if result.UpdateAvailable {
		t.Fatalf("result = %+v, want unverified on cancellation", result)
	}
}

func TestCheckSkipsDirtyAndDevelopmentBuilds(t *testing.T) {
	tests := []struct {
		name   string
		mutate func(*Build)
		reason string
	}{
		{
			name:   "dirty commit",
			mutate: func(build *Build) { build.Commit += DirtySuffix },
			reason: "dirty checkout",
		},
		{
			name:   "feature branch",
			mutate: func(build *Build) { build.Branch = "feature" },
			reason: "branch feature",
		},
		{
			name:   "development channel",
			mutate: func(build *Build) { build.Channel = "development" },
			reason: "build channel development",
		},
		{
			name:   "missing version",
			mutate: func(build *Build) { build.Version = "" },
			reason: "no release version",
		},
		{
			name:   "unversioned version",
			mutate: func(build *Build) { build.Version = "v0.0.12-dirty" },
			reason: "no release version",
		},
		{
			name:   "missing component",
			mutate: func(build *Build) { build.Component = "" },
			reason: "no release component",
		},
	}
	for _, test := range tests {
		t.Run(test.name, func(t *testing.T) {
			t.Setenv("GH_TOKEN", "")
			t.Setenv("GITHUB_TOKEN", "")
			requests := 0
			server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
				requests++
				http.Error(w, "unexpected request", http.StatusInternalServerError)
			}))
			t.Cleanup(server.Close)
			build := testBuild()
			test.mutate(&build)

			result := newTestClient(server).Check(context.Background(), build)

			if result.Checked || result.UpdateAvailable {
				t.Fatalf("result = %+v, want skipped", result)
			}
			if !strings.Contains(result.Notice, test.reason) {
				t.Fatalf("notice = %q, want reason containing %q", result.Notice, test.reason)
			}
			if requests != 0 {
				t.Fatalf("requests = %d, want 0 for development build", requests)
			}
		})
	}
}

func TestCheckNeedsOnlyOneCompleteCPUAssetGroup(t *testing.T) {
	const tag = "mytoolbox-v0.0.12"
	manifest := fmt.Sprintf(
		`{"schema_version":1,"tag_format":"{component}-v0.0.{sequence}","cpu_targets":{"native":{},"intel11":{}},"components":[{"id":%q,"version":%q,"release":true,"artifact":"{app}/%s"}]}`,
		testComponent, testNewVersion, testComponent,
	)
	server, _ := serveReleaseStub(t,
		stubResponse{body: manifest},
		stubResponse{body: releaseBody(tag, false, "mytoolbox-native-mytoolbox")})

	result := newTestClient(server).Check(context.Background(), testBuild())

	if !result.UpdateAvailable {
		t.Fatalf("result = %+v, want update when one CPU target has all assets", result)
	}
}

func TestExpandReleaseTag(t *testing.T) {
	if got := expandReleaseTag("{component}-v0.0.{sequence}", "mytoolbox", "v0.0.12"); got != "mytoolbox-v0.0.12" {
		t.Fatalf("expandReleaseTag sequence = %q", got)
	}
	if got := expandReleaseTag("{component}-{version}", "mytoolbox", "v0.0.12"); got != "mytoolbox-v0.0.12" {
		t.Fatalf("expandReleaseTag version = %q", got)
	}
	if got := expandReleaseTag("literal-{{x}}", "mytoolbox", "v0.0.12"); got != "literal-{x}" {
		t.Fatalf("expandReleaseTag escaped = %q", got)
	}
	if got := expandReleaseTag("{component}-{unknown}", "mytoolbox", "v0.0.12"); got != "" {
		t.Fatalf("expandReleaseTag unknown field = %q, want empty", got)
	}
	if got := expandReleaseTag("{component", "mytoolbox", "v0.0.12"); got != "" {
		t.Fatalf("expandReleaseTag unclosed = %q, want empty", got)
	}
}

func TestCheckAtStartupShowsUpdateActionAndOpensInstaller(t *testing.T) {
	const tag = "mytoolbox-v0.0.12"
	server, _ := serveReleaseStub(t,
		stubResponse{body: manifestBody(testNewVersion)},
		stubResponse{body: releaseBody(tag, false, "mytoolbox-native-mytoolbox")})

	var notified []string
	opened := ""
	options := StartupOptions{
		AppName: "MyToolbox",
		Build:   testBuild(),
		Client:  newTestClient(server),
		NotifyAction: func(ctx context.Context, appName, title, body, actionKey, actionLabel string) (string, error) {
			notified = []string{appName, title, body, actionKey, actionLabel}
			return "Update", nil
		},
		OpenInstaller: func(component string) error {
			opened = component
			return nil
		},
	}

	result := CheckAtStartup(context.Background(), options)

	if !result.UpdateAvailable {
		t.Fatalf("result = %+v, want update available", result)
	}
	if len(notified) != 5 {
		t.Fatalf("notification calls = %d, want 1", len(notified)/5)
	}
	if notified[0] != "MyToolbox" || !strings.Contains(notified[1], "Update available") ||
		!strings.Contains(notified[2], testNewVersion) || notified[3] != "Update" || notified[4] != "Update" {
		t.Fatalf("notification = %#v, want Update button and versions", notified)
	}
	if opened != testComponent {
		t.Fatalf("opened installer component = %q, want %q", opened, testComponent)
	}
}

func TestCheckAtStartupDismissedNotificationDoesNotOpenInstaller(t *testing.T) {
	const tag = "mytoolbox-v0.0.12"
	server, _ := serveReleaseStub(t,
		stubResponse{body: manifestBody(testNewVersion)},
		stubResponse{body: releaseBody(tag, false, "mytoolbox-native-mytoolbox")})
	notified := false
	opened := false
	options := StartupOptions{
		AppName: "MyToolbox",
		Build:   testBuild(),
		Client:  newTestClient(server),
		NotifyAction: func(context.Context, string, string, string, string, string) (string, error) {
			notified = true
			return "", nil
		},
		OpenInstaller: func(string) error {
			opened = true
			return nil
		},
	}

	result := CheckAtStartup(context.Background(), options)

	if !result.UpdateAvailable || !notified || opened {
		t.Fatalf("result=%+v notified=%v opened=%v, want notified without installer", result, notified, opened)
	}
}

func TestCheckAtStartupNoNotificationWhenCurrent(t *testing.T) {
	server, _ := serveReleaseStub(t,
		stubResponse{body: manifestBody(testLocalVersion)}, stubResponse{status: http.StatusNotFound})
	notified := false
	result := CheckAtStartup(context.Background(), StartupOptions{
		AppName: "MyToolbox",
		Build:   testBuild(),
		Client:  newTestClient(server),
		NotifyAction: func(context.Context, string, string, string, string, string) (string, error) {
			notified = true
			return "Update", nil
		},
	})

	if result.UpdateAvailable || notified {
		t.Fatalf("result=%+v notified=%v, want current without notification", result, notified)
	}
}

func TestCheckAtStartupDirtyBuildDoesNotNotifyOrRequest(t *testing.T) {
	t.Setenv("GH_TOKEN", "")
	t.Setenv("GITHUB_TOKEN", "")
	requests := 0
	server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		requests++
		http.Error(w, "unexpected request", http.StatusInternalServerError)
	}))
	t.Cleanup(server.Close)
	notified := false
	build := testBuild()
	build.Commit += DirtySuffix

	result := CheckAtStartup(context.Background(), StartupOptions{
		AppName: "MyToolbox",
		Build:   build,
		Client:  newTestClient(server),
		NotifyAction: func(context.Context, string, string, string, string, string) (string, error) {
			notified = true
			return "Update", nil
		},
	})

	if result.UpdateAvailable || notified || requests != 0 {
		t.Fatalf("result=%+v notified=%v requests=%d, want skipped", result, notified, requests)
	}
	if !strings.Contains(result.Notice, "dirty") {
		t.Fatalf("notice = %q, want dirty checkout", result.Notice)
	}
}

func TestOpenInstallerLaunchesSelectedApp(t *testing.T) {
	binDir := t.TempDir()
	capture := filepath.Join(t.TempDir(), "args")
	installer := filepath.Join(binDir, installerExecutable)
	script := "#!/bin/sh\nprintf '%s\\n' \"$@\" > \"$INSTALLER_CAPTURE\"\n"
	if err := os.WriteFile(installer, []byte(script), 0o700); err != nil {
		t.Fatal(err)
	}
	t.Setenv("PATH", binDir)
	t.Setenv("INSTALLER_CAPTURE", capture)

	if err := OpenInstaller("watchlistd"); err != nil {
		t.Fatalf("OpenInstaller error = %v", err)
	}
	deadline := time.Now().Add(2 * time.Second)
	for {
		data, err := os.ReadFile(capture)
		if err == nil {
			if string(data) != "--app\nwatchlistd\n" {
				t.Fatalf("installer args = %q, want --app watchlistd", data)
			}
			return
		}
		if time.Now().After(deadline) {
			t.Fatalf("installer was not launched: %v", err)
		}
		time.Sleep(10 * time.Millisecond)
	}
}

func TestOpenInstallerReportsMissingExecutable(t *testing.T) {
	t.Setenv("PATH", t.TempDir())
	err := OpenInstaller("mytoolbox")
	if err == nil || !strings.Contains(err.Error(), "not found") {
		t.Fatalf("OpenInstaller error = %v, want missing executable", err)
	}
}
