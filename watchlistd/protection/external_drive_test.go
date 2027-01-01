package protection

import (
	"context"
	"os"
	"path/filepath"
	"syscall"
	"testing"

	"github.com/stretchr/testify/require"
)

// TestProtectedExternalDriveOfflineAndRecovery simulates a protected folder on
// a removable drive that disappears while watchlistd restarts and later comes
// back. The daemon must report the existing protection as failed (not
// protected) while offline and remount the hidden backing once it returns.
func TestProtectedExternalDriveOfflineAndRecovery(t *testing.T) {
	outer := t.TempDir()
	stateRoot := t.TempDir()
	drive := filepath.Join(outer, "drive")
	folder := filepath.Join(drive, "media")
	require.NoError(t, os.MkdirAll(folder, 0o750))
	require.NoError(t, os.WriteFile(filepath.Join(folder, "Movie.mkv"), []byte("movie-content"), 0o640))
	marker := filepath.Join(stateRoot, "marked_folders.json")
	writeMarkers(t, marker, []string{folder})
	state := filepath.Join(stateRoot, "state")

	first := newTestManager(t, marker, state)
	requireProtected(t, first, folder)
	first.Close()

	offline := filepath.Join(outer, "drive-offline")
	require.NoError(t, os.Rename(drive, offline))

	// An existing protection record must stay unhealthy rather than claim
	// protection while both its mountpoint and backing are absent.
	second := newTestManager(t, marker, state)
	require.NoError(t, second.Recover(context.Background()))
	status := second.Status()
	require.Len(t, status.Folders, 1)
	require.Equal(t, StateFailed, status.Folders[0].State)
	require.False(t, status.Folders[0].Protected)
	require.True(t, status.Degraded)
	require.Contains(t, status.Folders[0].LastError, "missing")

	// A fresh daemon/state must ignore the nonexistent marker entry instead
	// of reporting degraded protection.
	fresh := newTestManager(t, marker, filepath.Join(stateRoot, "fresh-state"))
	require.NoError(t, fresh.Recover(context.Background()))
	require.Empty(t, fresh.Status().Folders)
	require.False(t, fresh.Status().Degraded)

	require.NoError(t, os.Rename(offline, drive))
	require.NoError(t, second.Recover(context.Background()))
	status = second.Status()
	require.Len(t, status.Folders, 1)
	require.Equal(t, StateProtected, status.Folders[0].State)
	require.True(t, status.Folders[0].Protected)
	require.False(t, status.Degraded)
	data, err := os.ReadFile(filepath.Join(folder, "Movie.mkv"))
	require.NoError(t, err)
	require.Equal(t, "movie-content", string(data))
	require.ErrorIs(t, os.Remove(filepath.Join(folder, "Movie.mkv")), syscall.EPERM)

	// Unprotect with the first manager, then verify the fresh manager (which
	// ignored the missing path while offline) discovers and protects it now.
	require.NoError(t, second.Unprotect(context.Background(), folder))
	require.NoError(t, fresh.Recover(context.Background()))
	require.Len(t, fresh.List(), 1)
	require.True(t, fresh.Status().Folders[0].Protected)
	require.ErrorIs(t, os.Remove(filepath.Join(folder, "Movie.mkv")), syscall.EPERM)
	require.NoError(t, fresh.Unprotect(context.Background(), folder))
	require.FileExists(t, filepath.Join(folder, "Movie.mkv"))
}
