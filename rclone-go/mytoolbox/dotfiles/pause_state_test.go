package dotfiles

import (
	"os"
	"path/filepath"
	"testing"

	"github.com/stretchr/testify/require"
)

func TestPauseStateMissingDefaultsToUnpaused(t *testing.T) {
	path := filepath.Join(t.TempDir(), pauseStateFilename)
	paused, err := loadPauseState(path)
	require.NoError(t, err)
	require.False(t, paused)
	require.NoFileExists(t, path)
}

func TestPauseStateRoundTrip(t *testing.T) {
	path := filepath.Join(t.TempDir(), "nested", pauseStateFilename)

	for _, want := range []bool{true, false, true} {
		require.NoError(t, savePauseState(path, want))
		paused, err := loadPauseState(path)
		require.NoError(t, err)
		require.Equal(t, want, paused)
	}

	info, err := os.Stat(path)
	require.NoError(t, err)
	require.Equal(t, os.FileMode(0o600), info.Mode().Perm())
}

func TestPauseStateCorruptionFailsClosed(t *testing.T) {
	for _, contents := range []string{"invalid JSON", "{}", "null", `{"paused":null}`, `{"paused":"false"}`} {
		t.Run(contents, func(t *testing.T) {
			path := filepath.Join(t.TempDir(), pauseStateFilename)
			require.NoError(t, os.WriteFile(path, []byte(contents), 0o600))

			_, err := loadPauseState(path)
			require.Error(t, err)

			w := newWatcher(t.TempDir(), path)
			require.True(t, w.IsPaused())
			require.Equal(t, dotfilesStatusPaused, w.CurrentStatus())

			w.SetPaused(false)
			require.False(t, w.IsPaused())

			paused, err := loadPauseState(path)
			require.NoError(t, err)
			require.False(t, paused)
		})
	}
}

func TestDefaultPauseStatePath(t *testing.T) {
	dataDir := t.TempDir()
	t.Setenv("XDG_DATA_HOME", dataDir)
	require.Equal(t, filepath.Join(dataDir, "mytoolbox", pauseStateFilename), defaultPauseStatePath())
}

func TestDefaultPauseStatePathFallsBackToHome(t *testing.T) {
	home := t.TempDir()
	t.Setenv("HOME", home)
	t.Setenv("XDG_DATA_HOME", "")
	require.Equal(t, filepath.Join(home, ".local", "share", "mytoolbox", pauseStateFilename), defaultPauseStatePath())
}

func TestPauseStateWriteFailureDoesNotChangeWatcherState(t *testing.T) {
	path := filepath.Join(t.TempDir(), pauseStateFilename)
	w := newWatcher(t.TempDir(), path)

	// A directory at the destination prevents atomic file replacement.
	require.NoError(t, os.Mkdir(path, 0o700))
	w.SetPaused(true)
	require.False(t, w.IsPaused())
	require.Equal(t, dotfilesStatusInitializing, w.CurrentStatus())

	require.NoError(t, os.Remove(path))
	w.SetPaused(true)
	require.True(t, w.IsPaused())

	require.NoError(t, os.Remove(path))
	require.NoError(t, os.Mkdir(path, 0o700))
	w.SetPaused(false)
	require.True(t, w.IsPaused())
	require.Equal(t, dotfilesStatusPaused, w.CurrentStatus())
	require.Empty(t, w.debounceEvents)
}
