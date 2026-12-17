package version

import (
	"context"
	"errors"
	"net/http"
	"net/http/httptest"
	"os"
	"os/exec"
	"path/filepath"
	"strings"
	"testing"

	"github.com/stretchr/testify/require"
)

func TestContractAPIURLFromRemote(t *testing.T) {
	for _, tc := range []struct {
		remote string
		want   string
	}{
		{"git@github.com:fork/dotfiles.git", "https://api.github.com/repos/fork/dotfiles"},
		{"https://github.com/fork/dotfiles.git", "https://api.github.com/repos/fork/dotfiles"},
		{"https://github.com/fork/dotfiles/", "https://api.github.com/repos/fork/dotfiles"},
		{"https://github.com/fork/dotfiles.git/", "https://api.github.com/repos/fork/dotfiles"},
		{"ssh://git@github.com/fork/dotfiles.git", "https://api.github.com/repos/fork/dotfiles"},
		{"git://github.com/fork/dotfiles.git", "https://api.github.com/repos/fork/dotfiles"},
		{"https://gitlab.com/fork/dotfiles.git", ""},
		{"https://github.com/fork", ""},
		{"", ""},
	} {
		require.Equal(t, tc.want, contractAPIURLFromRemote(tc.remote), tc.remote)
	}
}

func TestResolveContractRepoURLUsesConfigThenCheckoutRemote(t *testing.T) {
	require.Equal(t, "https://api.github.com/repos/configured/repo",
		resolveContractRepoURL(context.Background(), " https://api.github.com/repos/configured/repo ", ""))
	if _, err := exec.LookPath("git"); err != nil {
		t.Skip("git is required to derive the remote")
	}
	checkout := t.TempDir()
	init := exec.CommandContext(context.Background(), "git", "-C", checkout, "init")
	output, err := init.CombinedOutput()
	require.NoError(t, err, string(output))
	command := exec.CommandContext(context.Background(), "git", "-C", checkout, "remote", "add", "origin", "git@github.com:fork/dotfiles.git")
	output, err = command.CombinedOutput()
	require.NoError(t, err, string(output))
	require.Equal(t, "https://api.github.com/repos/fork/dotfiles",
		resolveContractRepoURL(context.Background(), "", checkout))
	require.Empty(t, resolveContractRepoURL(context.Background(), "", t.TempDir()))
}

func TestVerifyContractSkipsOriginWithoutConfiguredRepository(t *testing.T) {
	dir := writeCheckoutRevision(t)
	client := &http.Client{Transport: roundTripContractFunc(func(*http.Request) (*http.Response, error) {
		t.Fatal("an unconfigured repository must not query origin")
		return nil, errors.New("unexpected origin request")
	})}
	err := verifyContract(context.Background(), client, "", dir, dir,
		"sha256:compile", "abc", "main")
	require.NoError(t, err)
}

type roundTripContractFunc func(*http.Request) (*http.Response, error)

func (f roundTripContractFunc) RoundTrip(request *http.Request) (*http.Response, error) {
	return f(request)
}

func TestVerifyContractChecksTheCheckoutEvenOnDevelopmentBuilds(t *testing.T) {
	checkout := t.TempDir()
	marker := filepath.Join(checkout, ContractRevisionPath)
	require.NoError(t, os.MkdirAll(filepath.Dir(marker), 0o755))
	require.NoError(t, os.WriteFile(marker, []byte("sha256:checkout\n"), 0o644))
	err := verifyContract(context.Background(), nil, "", checkout, t.TempDir(),
		"sha256:compile", "abc-dirty", "feature")
	require.ErrorContains(t, err, "checkout")
}

func TestContractRevisionPathSupportsPrivateNestedCheckout(t *testing.T) {
	checkout := t.TempDir()
	privatePath := filepath.Join(checkout, "apps", filepath.FromSlash(ContractRevisionPath))
	require.NoError(t, os.MkdirAll(filepath.Dir(privatePath), 0o755))
	require.NoError(t, os.WriteFile(privatePath, []byte("sha256:private\n"), 0o644))
	require.Equal(t, filepath.ToSlash(filepath.Join("apps", ContractRevisionPath)),
		contractRevisionPath(checkout))
	revision, ok := readCheckoutContractRevision(checkout)
	require.True(t, ok)
	require.Equal(t, "sha256:private", revision)
}

const compileRevision = "sha256:compile"

func writeCheckoutRevision(t *testing.T) string {
	t.Helper()
	dir := t.TempDir()
	marker := filepath.Join(dir, ContractRevisionPath)
	require.NoError(t, os.MkdirAll(filepath.Dir(marker), 0o755))
	require.NoError(t, os.WriteFile(marker, []byte(compileRevision+"\n"), 0o644))
	return dir
}

func TestVerifyContractSkipsOriginForDirtyBuilds(t *testing.T) {
	t.Setenv("GH_TOKEN", "test-token")
	t.Setenv("GITHUB_TOKEN", "")
	server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		t.Errorf("a dirty build must not query origin: %s", r.URL)
		http.NotFound(w, r)
	}))
	defer server.Close()

	dir := writeCheckoutRevision(t)
	err := verifyContract(context.Background(), server.Client(), server.URL, dir, dir,
		"sha256:compile", "abc-dirty", "main")
	require.NoError(t, err)
}

func TestVerifyContractComparesRevisionWhenBuildCommitIsUnknown(t *testing.T) {
	t.Setenv("GH_TOKEN", "test-token")
	t.Setenv("GITHUB_TOKEN", "")
	server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		switch {
		case r.URL.Path == "/contents/"+ContractRevisionPath:
			_, _ = w.Write([]byte("sha256:origin\n"))
		case strings.HasPrefix(r.URL.Path, "/compare/"):
			t.Errorf("a build without a commit must not compare: %s", r.URL.Path)
			http.NotFound(w, r)
		default:
			t.Errorf("unexpected origin request: %s", r.URL)
			http.NotFound(w, r)
		}
	}))
	defer server.Close()

	dir := writeCheckoutRevision(t)
	// Without a recorded commit there is nothing to ask GitHub about, so the
	// revision difference stays conservative rather than silently passing.
	err := verifyContract(context.Background(), server.Client(), server.URL, dir, dir,
		"sha256:compile", "unknown", "main")
	require.ErrorContains(t, err, "origin/main")
}

func TestVerifyContractChecksOriginWhenCheckoutMatches(t *testing.T) {
	t.Setenv("GH_TOKEN", "test-token")
	t.Setenv("GITHUB_TOKEN", "")
	for _, tc := range []struct {
		name          string
		status        int
		body          string
		compareStatus string
		compareCode   int
		blocks        bool
	}{
		{"different contract", http.StatusOK, "sha256:origin", "ahead", 0, true},
		{"matching contract", http.StatusOK, "sha256:compile", "", 0, false},
		{"unexpected envelope", http.StatusOK, `{"content":"c2hhMjU2OmFiYw==","encoding":"base64"}`, "", 0, false},
		{"origin unavailable", http.StatusServiceUnavailable, "", "", 0, false},
	} {
		t.Run(tc.name, func(t *testing.T) {
			server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
				switch {
				case r.URL.Path == "/contents/"+ContractRevisionPath:
					if r.URL.Query().Get("ref") != "main" ||
						r.Header.Get("Authorization") != "Bearer test-token" || r.Header.Get("Accept") != "application/vnd.github.raw" {
						t.Error("origin request did not use the expected ref and headers")
					}
					w.WriteHeader(tc.status)
					_, _ = w.Write([]byte(tc.body))
				case strings.HasPrefix(r.URL.Path, "/compare/"):
					if !strings.Contains(r.URL.Path, "/compare/abc...main") {
						t.Errorf("unexpected compare request: %s", r.URL.Path)
					}
					if tc.compareCode != 0 {
						w.WriteHeader(tc.compareCode)
						return
					}
					w.WriteHeader(http.StatusOK)
					_, _ = w.Write([]byte(`{"status":"` + tc.compareStatus + `"}`))
				default:
					t.Errorf("unexpected origin request: %s", r.URL)
					http.NotFound(w, r)
				}
			}))
			defer server.Close()

			dir := writeCheckoutRevision(t)
			err := verifyContract(context.Background(), server.Client(), server.URL, dir, dir,
				"sha256:compile", "abc", "main")
			if tc.blocks {
				require.ErrorContains(t, err, "origin/main")
			} else {
				require.NoError(t, err)
			}
		})
	}
}

func TestVerifyContractOnlyBlocksWhenOriginIsAhead(t *testing.T) {
	t.Setenv("GH_TOKEN", "test-token")
	t.Setenv("GITHUB_TOKEN", "")
	for _, tc := range []struct {
		status string
		blocks bool
	}{
		{"ahead", true},
		{"diverged", true},
		{"behind", false},
		{"identical", false},
	} {
		t.Run(tc.status, func(t *testing.T) {
			server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
				switch {
				case r.URL.Path == "/contents/"+ContractRevisionPath:
					_, _ = w.Write([]byte("sha256:origin\n"))
				case strings.HasPrefix(r.URL.Path, "/compare/"):
					_, _ = w.Write([]byte(`{"status":"` + tc.status + `"}`))
				default:
					t.Errorf("unexpected origin request: %s", r.URL)
					http.NotFound(w, r)
				}
			}))
			defer server.Close()

			dir := writeCheckoutRevision(t)
			err := verifyContract(context.Background(), server.Client(), server.URL, dir, dir,
				"sha256:compile", "abc", "main")
			if tc.blocks {
				require.ErrorContains(t, err, "origin/main")
			} else {
				require.NoError(t, err)
			}
		})
	}
}

func TestVerifyContractFailsOpenWhenTheDirectionProbeCannotAnswer(t *testing.T) {
	t.Setenv("GH_TOKEN", "test-token")
	t.Setenv("GITHUB_TOKEN", "")
	for _, tc := range []struct {
		name string
		code int
		body string
	}{
		{"unpushed commit", http.StatusNotFound, ""},
		{"origin error", http.StatusInternalServerError, ""},
		{"malformed response", http.StatusOK, "not json"},
	} {
		t.Run(tc.name, func(t *testing.T) {
			server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
				switch {
				case r.URL.Path == "/contents/"+ContractRevisionPath:
					_, _ = w.Write([]byte("sha256:origin\n"))
				case strings.HasPrefix(r.URL.Path, "/compare/"):
					w.WriteHeader(tc.code)
					_, _ = w.Write([]byte(tc.body))
				default:
					t.Errorf("unexpected origin request: %s", r.URL)
					http.NotFound(w, r)
				}
			}))
			defer server.Close()

			dir := writeCheckoutRevision(t)
			err := verifyContract(context.Background(), server.Client(), server.URL, dir, dir,
				"sha256:compile", "abc", "main")
			require.NoError(t, err)
		})
	}
}
