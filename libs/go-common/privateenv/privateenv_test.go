package privateenv

import (
	"os"
	"path/filepath"
	"runtime"
	"testing"
)

func TestLookupParsesPrivateEnvValuesWithoutSourcingTheFile(t *testing.T) {
	privateRepo := t.TempDir()
	setPrivateRepo(t, privateRepo)
	marker := filepath.Join(t.TempDir(), "executed")
	contents := "# comment\n\n" +
		"GH_TOKEN='single quoted'\n" +
		"OMDB_API_KEY=\"double quoted\"\n" +
		"WATCHLISTD_JACKETT_API_KEY=plain=value\n" +
		"PRIVATEENV_TEST_COMMAND=$(touch " + marker + ")\n"
	writeEnv(t, privateRepo, contents)

	for name, want := range map[string]string{
		"GH_TOKEN":                   "single quoted",
		"OMDB_API_KEY":               "double quoted",
		"WATCHLISTD_JACKETT_API_KEY": "plain=value",
		"PRIVATEENV_TEST_COMMAND":    "$(touch " + marker + ")",
	} {
		got, ok := Lookup(name)
		if !ok || got != want {
			t.Errorf("Lookup(%q) did not return the expected value (present=%t, nonempty=%t)", name, ok, got != "")
		}
	}
	if _, err := os.Stat(marker); !os.IsNotExist(err) {
		t.Fatalf(".env content was executed; marker stat error = %v", err)
	}
}

func TestLookupEnvironmentOverridesPrivateEnv(t *testing.T) {
	privateRepo := t.TempDir()
	setPrivateRepo(t, privateRepo)
	writeEnv(t, privateRepo, "GH_TOKEN=file-token\n")
	t.Setenv("GH_TOKEN", "environment-token")

	if got, ok := Lookup("GH_TOKEN"); !ok || got != "environment-token" {
		t.Fatalf("Lookup(GH_TOKEN) did not return the environment value (present=%t, nonempty=%t)", ok, got != "")
	}
}

func TestEmptyEnvironmentValueOverridesPrivateEnv(t *testing.T) {
	privateRepo := t.TempDir()
	setPrivateRepo(t, privateRepo)
	writeEnv(t, privateRepo, "GH_TOKEN=file-token\n")
	t.Setenv("GH_TOKEN", "")

	if got, ok := Lookup("GH_TOKEN"); !ok || got != "" {
		t.Fatalf("Lookup(GH_TOKEN) did not preserve the explicit empty override (present=%t, empty=%t)", ok, got == "")
	}
}

func TestLookupNeverReadsDotfilesSyncEnv(t *testing.T) {
	privateRepo := t.TempDir()
	syncRepo := t.TempDir()
	setPrivateRepo(t, privateRepo)
	t.Setenv("DOTFILES_SYNC_REPO", syncRepo)
	writeEnv(t, syncRepo, "GH_TOKEN=sync-token\n")

	if got, ok := Lookup("GH_TOKEN"); ok || got != "" {
		t.Fatalf("Lookup(GH_TOKEN) returned a value from dotfiles-sync (present=%t, nonempty=%t)", ok, got != "")
	}
}

func TestLookupRejectsPrivateRepoAliasedToDotfilesSync(t *testing.T) {
	isolateSecretEnvironment(t)
	repo := t.TempDir()
	t.Setenv("DOTFILES_PRIVATE_REPO", repo)
	t.Setenv("DOTFILES_SYNC_REPO", repo)
	writeEnv(t, repo, "GH_TOKEN=sync-token\n")

	if got, ok := Lookup("GH_TOKEN"); ok || got != "" {
		t.Fatalf("Lookup(GH_TOKEN) returned a value from an aliased sync repo (present=%t, nonempty=%t)", ok, got != "")
	}
}

func TestLookupDoesNotGuessPrivateRepoFromHome(t *testing.T) {
	isolateSecretEnvironment(t)
	home := t.TempDir()
	privateRepo := filepath.Join(home, "private-checkout")
	t.Setenv("HOME", home)
	t.Setenv("DOTFILES_PRIVATE_REPO", "")
	t.Setenv("DOTFILES_SYNC_REPO", t.TempDir())
	writeEnv(t, privateRepo, "GH_TOKEN=home-token\n")

	if got, ok := Lookup("GH_TOKEN"); ok || got != "" {
		t.Fatalf("Lookup(GH_TOKEN) guessed a private repo path (present=%t, nonempty=%t)", ok, got != "")
	}
}

func TestLookupRejectsPrivateRepoSymlinkAliasToSync(t *testing.T) {
	if runtime.GOOS == "windows" {
		t.Skip("symlink creation may require elevated privileges on Windows")
	}
	syncRepo := t.TempDir()
	privateRepoParent := t.TempDir()
	privateRepoAlias := filepath.Join(privateRepoParent, "private-alias")
	if err := os.Symlink(syncRepo, privateRepoAlias); err != nil {
		t.Fatal(err)
	}
	setPrivateRepo(t, privateRepoAlias)
	t.Setenv("DOTFILES_SYNC_REPO", syncRepo)
	writeEnv(t, syncRepo, "GH_TOKEN=sync-token\n")

	if got, ok := Lookup("GH_TOKEN"); ok || got != "" {
		t.Fatalf("Lookup(GH_TOKEN) accepted a symlinked sync alias (present=%t, nonempty=%t)", ok, got != "")
	}
}

func TestLookupExpandsTildeInPrivateRepoPath(t *testing.T) {
	isolateSecretEnvironment(t)
	home := t.TempDir()
	privateRepo := filepath.Join(home, "private-checkout")
	t.Setenv("HOME", home)
	t.Setenv("DOTFILES_PRIVATE_REPO", "~/private-checkout")
	t.Setenv("DOTFILES_SYNC_REPO", t.TempDir())
	writeEnv(t, privateRepo, "GH_TOKEN=tilde-private-token\n")

	if got, ok := Lookup("GH_TOKEN"); !ok || got != "tilde-private-token" {
		t.Fatalf("Lookup(GH_TOKEN) did not return the expanded-path value (present=%t, nonempty=%t)", ok, got != "")
	}
}

func TestLookupRejectsEnvFileSymlink(t *testing.T) {
	if runtime.GOOS == "windows" {
		t.Skip("symlink creation may require elevated privileges on Windows")
	}
	privateRepo := t.TempDir()
	syncRepo := t.TempDir()
	setPrivateRepo(t, privateRepo)
	t.Setenv("DOTFILES_SYNC_REPO", syncRepo)
	writeEnv(t, syncRepo, "GH_TOKEN=sync-token\n")
	if err := os.Symlink(filepath.Join(syncRepo, ".env"), filepath.Join(privateRepo, ".env")); err != nil {
		t.Fatal(err)
	}

	if got, ok := Lookup("GH_TOKEN"); ok || got != "" {
		t.Fatalf("Lookup(GH_TOKEN) returned a value through a symlink (present=%t, nonempty=%t)", ok, got != "")
	}
}

func TestLookupRejectsInvalidVariableNames(t *testing.T) {
	for _, name := range []string{"", "lowercase", "1GH_TOKEN", "GH-TOKEN"} {
		if got, ok := Lookup(name); ok || got != "" {
			t.Errorf("Lookup(%q) returned an invalid variable (present=%t, nonempty=%t)", name, ok, got != "")
		}
	}
}

func setPrivateRepo(t *testing.T, path string) {
	t.Helper()
	isolateSecretEnvironment(t)
	t.Setenv("DOTFILES_PRIVATE_REPO", path)
	t.Setenv("DOTFILES_SYNC_REPO", t.TempDir())
}

func isolateSecretEnvironment(t *testing.T) {
	t.Helper()
	for _, name := range []string{"GH_TOKEN", "GITHUB_TOKEN", "OMDB_API_KEY", "WATCHLISTD_JACKETT_API_KEY"} {
		t.Setenv(name, "")
		if err := os.Unsetenv(name); err != nil {
			t.Fatal(err)
		}
	}
}

func writeEnv(t *testing.T, repo, contents string) {
	t.Helper()
	if err := os.MkdirAll(repo, 0o700); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(filepath.Join(repo, ".env"), []byte(contents), 0o600); err != nil {
		t.Fatal(err)
	}
}
