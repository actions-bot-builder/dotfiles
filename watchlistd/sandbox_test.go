package watchlist

import (
	"errors"
	"fmt"
	"os"
	"path/filepath"
	"strings"
	"testing"
	"time"

	catalogue "github.com/actions-bot-builder/dotfiles/watchlistd/catalogue"
	storage "github.com/actions-bot-builder/dotfiles/watchlistd/storage"
	watchorder "github.com/actions-bot-builder/dotfiles/watchlistd/watchorder"
	"github.com/stretchr/testify/require"
	"go.uber.org/goleak"
)

// testSandboxRoot is the tmpfs the suite writes into. Tests create journals,
// snapshots, caches and derived indexes continuously, and must not reach the
// developer's real home even when a test omits an explicit storage directory.
func testSandboxRoot() string {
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

type testEnvironmentValue struct {
	name  string
	value string
	set   bool
}

func setupTestSandbox(parent string) (string, func() error, error) {
	dir, err := os.MkdirTemp(parent, "watchlist-test-")
	if err != nil {
		return "", nil, fmt.Errorf("create test sandbox under %q: %w", parent, err)
	}
	cleanup := func() error {
		if err := os.RemoveAll(dir); err != nil {
			return fmt.Errorf("remove test sandbox %q: %w", dir, err)
		}
		return nil
	}

	home := filepath.Join(dir, "home")
	config := filepath.Join(dir, "config")
	cache := filepath.Join(dir, "cache")
	data := filepath.Join(dir, "data")
	tmp := filepath.Join(dir, "tmp")
	paths := []string{home, config, cache, data, tmp, filepath.Join(dir, "journal-index")}
	for _, path := range paths {
		if err := os.MkdirAll(path, 0o755); err != nil {
			setupErr := fmt.Errorf("create test sandbox directory %q: %w", path, err)
			return "", nil, errors.Join(setupErr, cleanup())
		}
	}

	// t.TempDir(), os.MkdirTemp() and caches follow these paths, keeping their
	// writes under the same disposable root.
	environment := []struct {
		name  string
		value string
	}{
		{name: "HOME", value: home},
		{name: "XDG_CONFIG_HOME", value: config},
		{name: "XDG_CACHE_HOME", value: cache},
		{name: "XDG_DATA_HOME", value: data},
		{name: "TMPDIR", value: tmp},
	}
	previous := make([]testEnvironmentValue, 0, len(environment))
	for _, item := range environment {
		value, set := os.LookupEnv(item.name)
		previous = append(previous, testEnvironmentValue{name: item.name, value: value, set: set})
		if err := os.Setenv(item.name, item.value); err != nil {
			setupErr := fmt.Errorf("set %s to test sandbox path %q: %w", item.name, item.value, err)
			for i := len(previous) - 1; i >= 0; i-- {
				restoreErr := restoreTestEnvironment(previous[i])
				if restoreErr != nil {
					setupErr = errors.Join(setupErr, restoreErr)
				}
			}
			return "", nil, errors.Join(setupErr, cleanup())
		}
	}

	return dir, cleanup, nil
}

func restoreTestEnvironment(previous testEnvironmentValue) error {
	if previous.set {
		if err := os.Setenv(previous.name, previous.value); err != nil {
			return fmt.Errorf("restore %s=%q: %w", previous.name, previous.value, err)
		}
		return nil
	}
	if err := os.Unsetenv(previous.name); err != nil {
		return fmt.Errorf("unset %s: %w", previous.name, err)
	}
	return nil
}

func runWithTestSandbox(parent string, run func() int) (code int, err error) {
	dir, cleanup, err := setupTestSandbox(parent)
	if err != nil {
		return 1, err
	}
	defer func() {
		if cleanupErr := cleanup(); cleanupErr != nil {
			if err == nil {
				code = 1
			}
			err = errors.Join(err, cleanupErr)
		}
	}()

	storage.JournalIndexDirOverride = filepath.Join(dir, "journal-index")
	catalogue.ImdbRequestInterval = time.Millisecond
	watchorder.AnilistSharedMu.Lock()
	watchorder.AnilistSharedClient = watchorder.NewAniListHTTPClient(time.Millisecond, watchorder.AnilistMaxRetries)
	watchorder.AnilistSharedMu.Unlock()
	return run(), nil
}

func TestMain(m *testing.M) {
	if err := os.Setenv("WATCHLISTD_DISABLE_DESKTOP_NOTIFICATIONS", "1"); err != nil {
		fmt.Fprintf(os.Stderr, "watchlistd test notifications: %v\n", err)
		os.Exit(1)
	}
	// Tests must not publish calendars through a developer's GitHub credentials.
	// Gist behavior is covered by the explicit HTTP stub tests below.
	for _, name := range []string{"GH_TOKEN", "GITHUB_TOKEN"} {
		if err := os.Setenv(name, ""); err != nil {
			fmt.Fprintf(os.Stderr, "watchlistd test credentials: %v\n", err)
			os.Exit(1)
		}
	}
	code, err := runWithTestSandbox(testSandboxRoot(), func() int {
		code := m.Run()
		if code == 0 {
			catalogue.CloseIdleConnections()
			if leakErr := goleak.Find(); leakErr != nil {
				fmt.Fprintf(os.Stderr, "watchlistd goroutine leak check: %v\n", leakErr)
				return 1
			}
		}
		return code
	})
	if err != nil {
		fmt.Fprintf(os.Stderr, "watchlistd test sandbox: %v\n", err)
	}
	os.Exit(code)
}

// The suite writes journals, snapshots and caches constantly. A test that
// forgets SetStorageConfig must still never touch the developer's real
// ~/.config/mymedia or ~/.cache, and t.TempDir() must stay off the SSD too.
func TestMainSandboxesWritesToRam(t *testing.T) {
	home := os.Getenv("HOME")
	require.NotEmpty(t, home)
	root := filepath.Dir(home)
	require.Contains(t, filepath.Base(root), "watchlist-test-")

	for _, name := range []string{
		"HOME", "XDG_CONFIG_HOME", "XDG_CACHE_HOME", "XDG_DATA_HOME", "TMPDIR",
	} {
		value := os.Getenv(name)
		require.NotEmptyf(t, value, "%s must be set by TestMain", name)
		relative, err := filepath.Rel(root, value)
		require.NoError(t, err)
		require.Falsef(t, relative == ".." || strings.HasPrefix(relative, ".."+string(filepath.Separator)),
			"%s=%q must live under the test sandbox %q", name, value, root)
	}
	relative, err := filepath.Rel(root, storage.JournalIndexDirOverride)
	require.NoError(t, err)
	require.False(t, relative == ".." || strings.HasPrefix(relative, ".."+string(filepath.Separator)))
}

func TestMainSandboxSetupFailureDoesNotRunSuite(t *testing.T) {
	testRoot := filepath.Dir(os.Getenv("HOME"))
	tempDir, err := os.MkdirTemp(testRoot, "watchlist-invalid-sandbox-parent-")
	require.NoError(t, err)
	t.Cleanup(func() {
		if err := os.RemoveAll(tempDir); err != nil {
			t.Errorf("remove sandbox test directory: %v", err)
		}
	})
	parent := filepath.Join(tempDir, "not-a-directory")
	relative, err := filepath.Rel(testRoot, parent)
	require.NoError(t, err)
	require.False(t, relative == ".." || strings.HasPrefix(relative, ".."+string(filepath.Separator)))
	require.NoError(t, os.WriteFile(parent, []byte("file"), 0o600))
	called := false

	code, err := runWithTestSandbox(parent, func() int {
		called = true
		return 0
	})

	require.ErrorContains(t, err, "create test sandbox under")
	require.ErrorContains(t, err, parent)
	require.Equal(t, 1, code)
	require.False(t, called, "the suite must not run when sandbox setup fails")
}
