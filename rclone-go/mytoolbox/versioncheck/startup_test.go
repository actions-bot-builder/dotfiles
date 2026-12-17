package versioncheck

import (
	"context"
	"fmt"
	"net/http"
	"net/http/httptest"
	"strings"
	"testing"
	"time"

	"github.com/stretchr/testify/require"
)

const (
	startupLocalCommit  = "aaaa1111aaaa1111"
	startupRemoteCommit = "bbbb2222bbbb2222"
)

// githubStub serves the commit endpoints VerifyStartup uses.
func githubStub(t *testing.T, commit, comparedStatus string) *httptest.Server {
	t.Helper()
	// Never borrow a real token from the environment.
	t.Setenv("GH_TOKEN", "test-token")
	t.Setenv("GITHUB_TOKEN", "")
	server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		switch {
		case r.URL.Path == "/commits":
			_, _ = fmt.Fprintf(w, `[{"sha":%q}]`, commit)
		case strings.HasPrefix(r.URL.Path, "/compare/"):
			if comparedStatus == "" {
				http.NotFound(w, r)
				return
			}
			_, _ = fmt.Fprintf(w, `{"status":%q}`, comparedStatus)
		default:
			http.NotFound(w, r)
		}
	}))
	t.Cleanup(server.Close)
	return server
}

func TestVerifyStartupRunsWhenCommitMatches(t *testing.T) {
	t.Setenv("GH_TOKEN", "test-token")
	server := githubStub(t, startupLocalCommit, "")

	verdict := newTestClient(server).VerifyStartup(context.Background(),
		t.TempDir(), Build{
			Commit: startupLocalCommit,
			Branch: "main",
		})

	require.True(t, verdict.Run)
	require.Empty(t, verdict.Reason)
	require.Empty(t, verdict.Notice)
}

func TestVerifyStartupBlocksWhenOriginIsAhead(t *testing.T) {
	server := githubStub(t, startupRemoteCommit, string(githubStatusAhead))

	verdict := newTestClient(server).VerifyStartup(context.Background(),
		t.TempDir(), Build{
			Commit: startupLocalCommit,
			Branch: "main",
		})

	require.False(t, verdict.Run, "a tray build behind origin must not start plugins")
	require.Equal(t, RemoteAhead, verdict.Order)
	require.Equal(t, startupRemoteCommit, verdict.RemoteCommit)
	require.Contains(t, verdict.Reason, "newer mytoolbox code")
}

func TestVerifyStartupBlocksWhenHistoriesDiverged(t *testing.T) {
	server := githubStub(t, startupRemoteCommit, string(githubStatusDiverged))

	verdict := newTestClient(server).VerifyStartup(context.Background(),
		t.TempDir(), Build{
			Commit: startupLocalCommit,
			Branch: "main",
		})

	require.False(t, verdict.Run)
	require.Equal(t, Diverged, verdict.Order)
}

func TestVerifyStartupRunsWhenOnlyTheLocalBuildIsAhead(t *testing.T) {
	server := githubStub(t, startupRemoteCommit, string(githubStatusBehind))

	verdict := newTestClient(server).VerifyStartup(context.Background(),
		t.TempDir(), Build{
			Commit: startupLocalCommit,
			Branch: "main",
		})

	require.True(t, verdict.Run, "an unpushed local commit is not a stale build")
	require.Equal(t, LocalAhead, verdict.Order)
}

func TestVerifyStartupRunsWhenTheComparisonIsUnavailable(t *testing.T) {
	server := githubStub(t, startupRemoteCommit, "")

	verdict := newTestClient(server).VerifyStartup(context.Background(),
		t.TempDir(), Build{
			Commit: startupLocalCommit,
			Branch: "main",
		})

	require.True(t, verdict.Run)
	require.Equal(t, Unverified, verdict.Order)
}

func TestVerifyStartupSkipsRemoteChecksForADirtyCheckout(t *testing.T) {
	requests := 0
	server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		requests++
		http.NotFound(w, r)
	}))
	t.Cleanup(server.Close)

	verdict := newTestClient(server).VerifyStartup(context.Background(), t.TempDir(), Build{
		Commit: startupLocalCommit + "-dirty",
		Branch: "main",
	})

	require.True(t, verdict.Run)
	require.Equal(t, "dirty checkout", verdict.Notice)
	require.Zero(t, requests, "a development build must not call GitHub")
}

func TestVerifyStartupSkipsRemoteChecksOffMaster(t *testing.T) {
	requests := 0
	server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		requests++
		http.NotFound(w, r)
	}))
	t.Cleanup(server.Close)

	verdict := newTestClient(server).VerifyStartup(context.Background(), t.TempDir(), Build{
		Commit: startupLocalCommit,
		Branch: "feature",
	})

	require.True(t, verdict.Run)
	require.Equal(t, "branch feature", verdict.Notice)
	require.Zero(t, requests)
}

func TestVerifyStartupRunsWhenOriginIsUnreachable(t *testing.T) {
	server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, _ *http.Request) {
		w.WriteHeader(http.StatusInternalServerError)
	}))
	t.Cleanup(server.Close)

	client := newTestClient(server)
	client.retryDelay = 5 * time.Millisecond
	client.verifyTimeout = 40 * time.Millisecond

	verdict := client.VerifyStartup(context.Background(), t.TempDir(), Build{
		Commit: startupLocalCommit,
		Branch: "main",
	})

	require.True(t, verdict.Run, "an offline machine must still start")
	require.Empty(t, verdict.Reason)
}
