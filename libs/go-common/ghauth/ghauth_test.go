package ghauth

import (
	"os"
	"path/filepath"
	"runtime"
	"testing"
)

func isolateTokenEnvironment(t *testing.T, privateRepo string) {
	t.Helper()
	for _, name := range []string{"GH_TOKEN", "GITHUB_TOKEN"} {
		t.Setenv(name, "")
		if err := os.Unsetenv(name); err != nil {
			t.Fatal(err)
		}
	}
	t.Setenv("DOTFILES_PRIVATE_REPO", privateRepo)
	t.Setenv("DOTFILES_SYNC_REPO", t.TempDir())
}

func writePrivateEnv(t *testing.T, repo, contents string) {
	t.Helper()
	if err := os.MkdirAll(repo, 0o700); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(filepath.Join(repo, ".env"), []byte(contents), 0o600); err != nil {
		t.Fatal(err)
	}
}

func TestTokenReadsPrivateRepositoryEnv(t *testing.T) {
	repo := t.TempDir()
	isolateTokenEnvironment(t, repo)
	writePrivateEnv(t, repo, "GH_TOKEN='private-token'\n")

	if got := Token(); got != "private-token" {
		t.Fatal("Token() did not return the configured private-repository token")
	}
}

func TestTokenPrefersProcessEnvironment(t *testing.T) {
	repo := t.TempDir()
	isolateTokenEnvironment(t, repo)
	writePrivateEnv(t, repo, "GH_TOKEN=private-token\n")
	t.Setenv("GH_TOKEN", "environment-token")

	if got := Token(); got != "environment-token" {
		t.Fatal("Token() did not return the configured environment token")
	}
}

func TestTokenUsesGitHubTokenEnvironmentFallback(t *testing.T) {
	repo := t.TempDir()
	isolateTokenEnvironment(t, repo)
	writePrivateEnv(t, repo, "GH_TOKEN=private-token\n")
	t.Setenv("GITHUB_TOKEN", "github-environment-token")

	if got := Token(); got != "github-environment-token" {
		t.Fatal("Token() did not return the configured GITHUB_TOKEN value")
	}
}

func TestEmptyTokenEnvironmentDisablesPrivateRepoFallback(t *testing.T) {
	repo := t.TempDir()
	isolateTokenEnvironment(t, repo)
	writePrivateEnv(t, repo, "GH_TOKEN=private-token\n")
	t.Setenv("GH_TOKEN", "")

	if got := Token(); got != "" {
		t.Fatal("Token() did not honor the explicit empty environment")
	}
}

func TestTokenNeverReadsSyncRepositoryEnv(t *testing.T) {
	privateRepo := t.TempDir()
	syncRepo := t.TempDir()
	isolateTokenEnvironment(t, privateRepo)
	t.Setenv("DOTFILES_SYNC_REPO", syncRepo)
	writePrivateEnv(t, syncRepo, "GH_TOKEN=sync-token\n")

	if got := Token(); got != "" {
		t.Fatal("Token() read a value from the sync checkout")
	}
}

func TestTokenDoesNotInvokeGhCLI(t *testing.T) {
	if runtime.GOOS == "windows" {
		t.Skip("the fake gh CLI is a Unix shell script")
	}
	repo := t.TempDir()
	isolateTokenEnvironment(t, repo)
	marker := filepath.Join(t.TempDir(), "called")
	bin := t.TempDir()
	if err := os.WriteFile(filepath.Join(bin, "gh"), []byte("#!/bin/sh\ntouch \"$GH_MARKER\"\n"), 0o700); err != nil {
		t.Fatal(err)
	}
	t.Setenv("GH_MARKER", marker)
	t.Setenv("PATH", bin)

	if got := Token(); got != "" {
		t.Fatal("Token() returned a value without environment or private credentials")
	}
	if _, err := os.Stat(marker); !os.IsNotExist(err) {
		t.Fatalf("gh CLI was invoked, marker stat error = %v", err)
	}
}
