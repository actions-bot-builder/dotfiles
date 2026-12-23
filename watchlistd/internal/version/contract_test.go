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

const (
	testReleaseTag      = "watchlistd-v0.0.1"
	testReleaseManifest = `{"schema_version":1,"tag_format":"{component}-v0.0.{sequence}","components":[{"id":"watchlistd","version":"v0.0.1","release":true}]}`
	testReleaseBody     = `{"tag_name":"watchlistd-v0.0.1","draft":false,"assets":[{"name":"watchlistd-native-watchlistd","state":"uploaded"}]}`
)

type contractOriginConfig struct {
	manifestStatus int
	manifestBody   string
	releaseStatus  int
	releaseBody    string
	contractStatus int
	contractBody   string
	compareStatus  string
	compareCode    int
	compareBody    string
	failCompare    bool
	failContract   bool
}

func writeContractStub(w http.ResponseWriter, status int, body, fallback string) {
	if status == 0 {
		status = http.StatusOK
	}
	if body == "" {
		body = fallback
	}
	w.WriteHeader(status)
	_, _ = w.Write([]byte(body))
}

func newContractOriginServer(t *testing.T, cfg contractOriginConfig) *httptest.Server {
	t.Helper()
	t.Setenv("GH_TOKEN", "test-token")
	t.Setenv("GITHUB_TOKEN", "")
	server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		switch {
		case r.URL.Path == "/contents/"+releaseManifestPath:
			if r.Header.Get("Authorization") != "Bearer test-token" ||
				r.Header.Get("Accept") != "application/vnd.github.raw" {
				t.Error("manifest request did not use the expected headers")
			}
			writeContractStub(w, cfg.manifestStatus, cfg.manifestBody, testReleaseManifest)
		case r.URL.Path == "/releases/tags/"+testReleaseTag:
			if r.Header.Get("Authorization") != "Bearer test-token" {
				t.Error("release request did not use the expected authorization")
			}
			writeContractStub(w, cfg.releaseStatus, cfg.releaseBody, testReleaseBody)
		case r.URL.Path == "/contents/"+ContractRevisionPath:
			if cfg.failContract {
				t.Errorf("contract revision must not be fetched for this case: %s", r.URL)
			}
			if r.URL.Query().Get("ref") != testReleaseTag ||
				r.Header.Get("Authorization") != "Bearer test-token" ||
				r.Header.Get("Accept") != "application/vnd.github.raw" {
				t.Error("contract request did not use the expected release ref and headers")
			}
			writeContractStub(w, cfg.contractStatus, cfg.contractBody, "sha256:origin\n")
		case strings.HasPrefix(r.URL.Path, "/compare/"):
			if cfg.failCompare {
				t.Errorf("compare request must not be made for this case: %s", r.URL.Path)
			}
			expected := "/compare/abc..." + testReleaseTag
			if r.URL.Path != expected {
				t.Errorf("unexpected compare request: %s, want %s", r.URL.Path, expected)
			}
			if cfg.compareCode != 0 {
				writeContractStub(w, cfg.compareCode, cfg.compareBody, "")
				return
			}
			status := cfg.compareStatus
			if status == "" {
				status = "ahead"
			}
			writeContractStub(w, http.StatusOK, cfg.compareBody, `{"status":"`+status+`"}`)
		default:
			t.Errorf("unexpected origin request: %s", r.URL)
			http.NotFound(w, r)
		}
	}))
	t.Cleanup(server.Close)
	return server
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
	server := newContractOriginServer(t, contractOriginConfig{
		contractBody: "sha256:origin\n",
		failCompare:  true,
	})

	dir := writeCheckoutRevision(t)
	// Without a recorded commit there is nothing to ask GitHub about, so the
	// revision difference stays conservative rather than silently passing.
	err := verifyContract(context.Background(), server.Client(), server.URL, dir, dir,
		"sha256:compile", "unknown", "main")
	require.ErrorContains(t, err, "release "+testReleaseTag)
}

func TestVerifyContractChecksOriginWhenCheckoutMatches(t *testing.T) {
	for _, tc := range []struct {
		name string
		cfg  contractOriginConfig
		// blocks expects a contract mismatch against a published release ahead
		// of the build.
		blocks bool
	}{
		{
			name:   "different contract",
			cfg:    contractOriginConfig{contractBody: "sha256:origin\n", compareStatus: "ahead"},
			blocks: true,
		},
		{
			name: "matching contract",
			cfg:  contractOriginConfig{contractBody: compileRevision + "\n"},
		},
		{
			name: "unexpected envelope",
			cfg: contractOriginConfig{
				contractBody: `{"content":"c2hhMjU2OmFiYw==","encoding":"base64"}`,
			},
		},
		{
			name: "origin unavailable",
			cfg:  contractOriginConfig{contractStatus: http.StatusServiceUnavailable},
		},
		{
			name: "release not published",
			cfg:  contractOriginConfig{releaseStatus: http.StatusNotFound, failContract: true},
		},
		{
			name: "draft release",
			cfg: contractOriginConfig{
				releaseBody:  `{"tag_name":"watchlistd-v0.0.1","draft":true,"assets":[{"name":"watchlistd-native-watchlistd","state":"uploaded"}]}`,
				failContract: true,
			},
		},
		{
			name: "release without assets",
			cfg: contractOriginConfig{
				releaseBody:  `{"tag_name":"watchlistd-v0.0.1","draft":false,"assets":[]}`,
				failContract: true,
			},
		},
		{
			name: "invalid manifest",
			cfg: contractOriginConfig{
				manifestBody: `{"schema_version":2}`,
				failContract: true,
			},
		},
		{
			name:   "manifest unavailable",
			cfg:    contractOriginConfig{manifestStatus: http.StatusServiceUnavailable, failContract: true},
			blocks: false,
		},
	} {
		t.Run(tc.name, func(t *testing.T) {
			server := newContractOriginServer(t, tc.cfg)
			dir := writeCheckoutRevision(t)
			err := verifyContract(context.Background(), server.Client(), server.URL, dir, dir,
				"sha256:compile", "abc", "main")
			if tc.blocks {
				require.ErrorContains(t, err, "release "+testReleaseTag)
			} else {
				require.NoError(t, err)
			}
		})
	}
}

func TestVerifyContractOnlyBlocksWhenThePublishedReleaseIsAhead(t *testing.T) {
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
			server := newContractOriginServer(t, contractOriginConfig{
				contractBody:  "sha256:origin\n",
				compareStatus: tc.status,
			})
			dir := writeCheckoutRevision(t)
			err := verifyContract(context.Background(), server.Client(), server.URL, dir, dir,
				"sha256:compile", "abc", "main")
			if tc.blocks {
				require.ErrorContains(t, err, "release "+testReleaseTag)
			} else {
				require.NoError(t, err)
			}
		})
	}
}

func TestVerifyContractFailsOpenWhenTheDirectionProbeCannotAnswer(t *testing.T) {
	for _, tc := range []struct {
		name string
		cfg  contractOriginConfig
	}{
		{
			name: "unpushed commit",
			cfg:  contractOriginConfig{contractBody: "sha256:origin\n", compareCode: http.StatusNotFound},
		},
		{
			name: "origin error",
			cfg:  contractOriginConfig{contractBody: "sha256:origin\n", compareCode: http.StatusInternalServerError},
		},
		{
			name: "malformed response",
			cfg: contractOriginConfig{
				contractBody: "sha256:origin\n",
				compareBody:  "not json",
			},
		},
	} {
		t.Run(tc.name, func(t *testing.T) {
			server := newContractOriginServer(t, tc.cfg)
			dir := writeCheckoutRevision(t)
			err := verifyContract(context.Background(), server.Client(), server.URL, dir, dir,
				"sha256:compile", "abc", "main")
			require.NoError(t, err)
		})
	}
}

func TestContractMismatchMessagesRecommendTheComponentInstallTarget(t *testing.T) {
	t.Run("checkout", func(t *testing.T) {
		checkout := t.TempDir()
		marker := filepath.Join(checkout, ContractRevisionPath)
		require.NoError(t, os.MkdirAll(filepath.Dir(marker), 0o755))
		require.NoError(t, os.WriteFile(marker, []byte("sha256:checkout\n"), 0o644))
		err := verifyContract(context.Background(), nil, "", checkout, t.TempDir(),
			compileRevision, "abc-dirty", "main")
		require.ErrorContains(t, err, "make -C watchlistd install")
		require.NotContains(t, err.Error(), "make install-watchlistd")
	})

	for _, tc := range []struct {
		name   string
		commit string
		cfg    contractOriginConfig
	}{
		{
			name:   "origin without build commit",
			commit: "unknown",
			cfg:    contractOriginConfig{contractBody: "sha256:origin\n", failCompare: true},
		},
		{
			name:   "origin ahead",
			commit: "abc",
			cfg:    contractOriginConfig{contractBody: "sha256:origin\n", compareStatus: "ahead"},
		},
	} {
		t.Run(tc.name, func(t *testing.T) {
			server := newContractOriginServer(t, tc.cfg)
			dir := writeCheckoutRevision(t)
			err := verifyContract(context.Background(), server.Client(), server.URL, dir, dir,
				compileRevision, tc.commit, "main")
			require.Error(t, err)
			require.ErrorContains(t, err, "release "+testReleaseTag)
			require.ErrorContains(t, err, "make -C watchlistd install")
			require.NotContains(t, err.Error(), "make install-watchlistd")
		})
	}
}
