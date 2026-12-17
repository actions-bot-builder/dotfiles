package versioncheck

import (
	"context"
	"net/http"
	"net/http/httptest"
	"testing"
	"time"
)

func commitsServer(t *testing.T, sha string) *httptest.Server {
	t.Helper()
	return httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		if r.URL.Path == "/commits" {
			w.WriteHeader(http.StatusOK)
			_, _ = w.Write([]byte(`[{"sha":"` + sha + `"}]`))
			return
		}
		http.NotFound(w, r)
	}))
}

// Keep the developer's gh CLI login out of these cases: they never need auth.
func withoutGitHubAuth(t *testing.T) {
	t.Helper()
	t.Setenv("GH_TOKEN", "")
	t.Setenv("GITHUB_TOKEN", "")
}

func newTestClient(server *httptest.Server) *Client {
	client := NewClient(nil)
	client.repoURL = server.URL
	client.retryDelay = time.Millisecond
	return client
}

func TestWaitForMatch_Success(t *testing.T) {
	t.Setenv("GH_TOKEN", "")
	t.Setenv("GITHUB_TOKEN", "")

	ts := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		if r.Header.Get("Authorization") != "Bearer test-token" {
			t.Error("GitHub request did not include the expected authorization")
		}
		w.WriteHeader(http.StatusOK)
		_, _ = w.Write([]byte(`[{"sha":"abcdef123456"}]`))
	}))
	defer ts.Close()

	t.Setenv("GH_TOKEN", "test-token")

	matches, remote := newTestClient(ts).WaitForMatch(context.Background(), "abcdef123456", t.TempDir())
	if !matches {
		t.Error("Expected match to be true")
	}
	if remote != "abcdef123456" {
		t.Errorf("Expected remote 'abcdef123456', got %s", remote)
	}
}

func TestWaitForMatchQueriesMyToolboxSourcePath(t *testing.T) {
	withoutGitHubAuth(t)
	const commit = "abcdef123456"
	ts := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		if r.URL.Path != "/commits" {
			t.Errorf("unexpected endpoint path %q", r.URL.Path)
		}
		if got := r.URL.Query().Get("path"); got != "rclone-go/mytoolbox" {
			t.Errorf("commit query path = %q, want rclone-go/mytoolbox", got)
		}
		if got := r.URL.Query().Get("per_page"); got != "1" {
			t.Errorf("commit query per_page = %q, want 1", got)
		}
		_, _ = w.Write([]byte(`[{"sha":"` + commit + `"}]`))
	}))
	defer ts.Close()

	matches, remote := newTestClient(ts).WaitForMatch(context.Background(), commit, t.TempDir())
	if !matches || remote != commit {
		t.Fatalf("WaitForMatch() = (%v, %q), want (true, %q)", matches, remote, commit)
	}
}

func TestWaitForMatch_Mismatch(t *testing.T) {
	withoutGitHubAuth(t)
	ts := commitsServer(t, "abcdef123456")
	defer ts.Close()

	matches, remote := newTestClient(ts).WaitForMatch(context.Background(), "wrong", t.TempDir())
	if matches {
		t.Error("Expected match to be false")
	}
	if remote != "abcdef123456" {
		t.Errorf("Expected remote 'abcdef123456', got %s", remote)
	}
}

func TestWaitForMatch_RetriesOnError(t *testing.T) {
	withoutGitHubAuth(t)
	requests := 0
	ts := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, _ *http.Request) {
		requests++
		if requests < 3 {
			w.WriteHeader(http.StatusInternalServerError)
			return
		}
		w.WriteHeader(http.StatusOK)
		_, _ = w.Write([]byte(`[{"sha":"abcdef123456"}]`))
	}))
	defer ts.Close()

	matches, _ := newTestClient(ts).WaitForMatch(context.Background(), "abcdef123456", t.TempDir())
	if !matches {
		t.Error("Expected eventual match")
	}
	if requests != 3 {
		t.Errorf("Expected 3 requests, got %d", requests)
	}
}

func TestWaitForMatch_RetriesOn4xxError(t *testing.T) {
	withoutGitHubAuth(t)
	requests := 0
	ts := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, _ *http.Request) {
		requests++
		if requests < 2 {
			w.WriteHeader(http.StatusUnauthorized)
			return
		}
		w.WriteHeader(http.StatusOK)
		_, _ = w.Write([]byte(`[{"sha":"abcdef123456"}]`))
	}))
	defer ts.Close()

	matches, _ := newTestClient(ts).WaitForMatch(context.Background(), "abcdef123456", t.TempDir())
	if !matches {
		t.Error("Expected eventual match")
	}
	if requests != 2 {
		t.Errorf("Expected 2 requests, got %d", requests)
	}
}

// Used to hang the daemon before any plugin started.
func TestWaitForMatch_GivesUpWhenOriginIsUnreachable(t *testing.T) {
	withoutGitHubAuth(t)
	ts := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, _ *http.Request) {
		w.WriteHeader(http.StatusInternalServerError)
	}))
	defer ts.Close()

	client := newTestClient(ts)
	client.retryDelay = 5 * time.Millisecond
	client.verifyTimeout = 30 * time.Millisecond

	start := time.Now()
	matches, remote := client.WaitForMatch(context.Background(), "abcdef123456", t.TempDir())
	elapsed := time.Since(start)

	if matches {
		t.Error("Expected no match when origin cannot be reached")
	}
	if remote != "" {
		t.Errorf("Expected no remote SHA, got %q", remote)
	}
	// An empty SHA becomes Unverified in the caller.
	if elapsed > 5*time.Second {
		t.Fatalf("WaitForMatch took %s, the startup budget was 30ms", elapsed)
	}
}

func TestWaitForMatch_HonoursCallerCancellation(t *testing.T) {
	withoutGitHubAuth(t)
	ts := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, _ *http.Request) {
		w.WriteHeader(http.StatusInternalServerError)
	}))
	defer ts.Close()

	client := newTestClient(ts)
	client.verifyTimeout = time.Hour

	ctx, cancel := context.WithCancel(context.Background())
	cancel()
	if matches, remote := client.WaitForMatch(ctx, "abcdef123456", t.TempDir()); matches || remote != "" {
		t.Errorf("Expected (false, \"\"), got (%v, %q)", matches, remote)
	}
}

func TestNewClient_BoundsTheStartupCheck(t *testing.T) {
	client := NewClient(nil)

	if client.verifyTimeout <= 0 || client.verifyTimeout > time.Minute {
		t.Errorf("Expected a bounded startup timeout, got %s", client.verifyTimeout)
	}
	// One transient 5xx must not skip the check entirely.
	if client.retryDelay <= 0 || client.retryDelay >= client.verifyTimeout {
		t.Errorf("Expected a retry delay below the timeout, got %s and %s",
			client.retryDelay, client.verifyTimeout)
	}
}

func TestCompare_ReportsWhichSideIsNewer(t *testing.T) {
	withoutGitHubAuth(t)
	status := string(githubStatusAhead)
	var comparedPath string
	ts := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		comparedPath = r.URL.Path
		if r.URL.Query().Get("status") != "" {
			t.Errorf("unexpected query: %s", r.URL.RawQuery)
		}
		w.WriteHeader(http.StatusOK)
		_, _ = w.Write([]byte(`{"status":"` + status + `"}`))
	}))
	defer ts.Close()

	client := newTestClient(ts)
	ctx := context.Background()

	if order := client.Compare(ctx, "local-build", "remote-head", t.TempDir()); order != RemoteAhead {
		t.Errorf("Expected RemoteAhead, got %q", order)
	}
	if comparedPath != "/compare/local-build...remote-head" {
		t.Errorf("Expected the compare route, got %q", comparedPath)
	}

	status = string(githubStatusBehind)
	if order := client.Compare(ctx, "local-build", "remote-head", t.TempDir()); order != LocalAhead {
		t.Errorf("Expected LocalAhead, got %q", order)
	}

	status = string(githubStatusDiverged)
	if order := client.Compare(ctx, "local-build", "remote-head", t.TempDir()); order != Diverged {
		t.Errorf("Expected Diverged, got %q", order)
	}

	status = string(githubStatusIdentical)
	if order := client.Compare(ctx, "local-build", "remote-head", t.TempDir()); order != Unverified {
		t.Errorf("Expected Unverified, got %q", order)
	}
}

func TestCompare_TreatsUnknownOrFailedComparisonsAsUnverified(t *testing.T) {
	withoutGitHubAuth(t)
	ts := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		http.NotFound(w, r)
	}))
	defer ts.Close()

	client := newTestClient(ts)
	ctx := context.Background()

	// An unpushed commit is exactly what an install-before-push looks like.
	if order := client.Compare(ctx, "local-build", "remote-head", t.TempDir()); order != Unverified {
		t.Errorf("Expected Unverified for an unpushed commit, got %q", order)
	}
	if order := client.Compare(ctx, "", "remote-head", t.TempDir()); order != Unverified {
		t.Errorf("Expected Unverified without a local commit, got %q", order)
	}
}
