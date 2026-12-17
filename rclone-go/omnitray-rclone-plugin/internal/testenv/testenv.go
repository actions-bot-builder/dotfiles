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
	"path/filepath"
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
