// Package testenv puts a package's tests inside one RAM-backed directory.
//
// The plugin resolves its config, cache, log and temporary paths from HOME and
// the XDG variables. A unit test must never read or write the developer's real
// ~/.config, ~/.cache or ~/.local: the files there belong to the running
// service, and continuous test runs would also wear the SSD. Sandbox() points
// every one of those variables at a fresh directory on tmpfs, which is removed
// when the tests finish.
package testenv

import (
	"os"
	"os/exec"
	"path/filepath"
	"testing"
)

// Sandbox creates the isolated environment and returns the cleanup function.
// Call it from TestMain before m.Run(); a failure to create the directory keeps
// the inherited environment rather than failing the package.
func Sandbox() func() {
	dir, err := os.MkdirTemp(RAMRoot(), "omnitray-rclone-plugin-test-")
	if err != nil {
		return func() {}
	}
	for _, name := range []string{"home", "config", "cache", "data", "state", "tmp", "log"} {
		_ = os.MkdirAll(filepath.Join(dir, name), 0o750)
	}
	_ = os.Setenv("HOME", filepath.Join(dir, "home"))
	_ = os.Setenv("XDG_CONFIG_HOME", filepath.Join(dir, "config"))
	_ = os.Setenv("XDG_CACHE_HOME", filepath.Join(dir, "cache"))
	_ = os.Setenv("XDG_DATA_HOME", filepath.Join(dir, "data"))
	_ = os.Setenv("XDG_STATE_HOME", filepath.Join(dir, "state"))
	// t.TempDir() and os.MkdirTemp() follow TMPDIR, so every per-test tree is
	// on RAM too.
	_ = os.Setenv("TMPDIR", filepath.Join(dir, "tmp"))
	return func() { _ = os.RemoveAll(dir) }
}

// RAMRoot is the tmpfs tests should write to: /dev/shm first, then the user's
// runtime dir, then the system temp location.
func RAMRoot() string {
	if root := os.Getenv("DOTFILES_TEST_TMPDIR"); root != "" {
		return root
	}
	if info, err := os.Stat("/dev/shm"); err == nil && info.IsDir() {
		return "/dev/shm"
	}
	if runtime := os.Getenv("XDG_RUNTIME_DIR"); runtime != "" {
		if info, err := os.Stat(runtime); err == nil && info.IsDir() {
			return runtime
		}
	}
	return os.TempDir()
}

// ExecutableTempDir returns a temporary directory on a filesystem that allows
// executing files. Some container runtimes mount /dev/shm with noexec, while
// RAMRoot is still the right place for bulk test data. Tests that put command
// shims on PATH need a separate location because exec.LookPath rejects files
// on noexec mounts as if they were absent.
func ExecutableTempDir(t testing.TB) string {
	t.Helper()

	candidates := []string{os.Getenv("DOTFILES_TEST_EXEC_TMPDIR"), "/tmp"}
	if executable, err := os.Executable(); err == nil {
		candidates = append(candidates, filepath.Dir(executable))
	}

	seen := make(map[string]struct{}, len(candidates))
	for _, parent := range candidates {
		if parent == "" {
			continue
		}
		if _, ok := seen[parent]; ok {
			continue
		}
		seen[parent] = struct{}{}

		dir, err := os.MkdirTemp(parent, "omnitray-rclone-exec-test-")
		if err != nil {
			continue
		}
		probe := filepath.Join(dir, "exec-probe")
		if err := os.WriteFile(probe, []byte("#!/bin/sh\nexit 0\n"), 0o700); err == nil {
			if err := exec.Command(probe).Run(); err == nil {
				t.Cleanup(func() { _ = os.RemoveAll(dir) })
				return dir
			}
		}
		_ = os.RemoveAll(dir)
	}

	t.Fatalf("could not find a writable temporary directory that permits execution; set DOTFILES_TEST_EXEC_TMPDIR")
	return ""
}
