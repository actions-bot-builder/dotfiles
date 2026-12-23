//go:build linux

package watchlist

import (
	"errors"
	"os"
	"path/filepath"
	"testing"

	"github.com/stretchr/testify/require"
)

func useStorageBaseDir(t *testing.T, dir string) {
	t.Helper()
	storageMu.Lock()
	previous := customStorage
	customStorage = &StorageConfig{BaseDir: dir}
	storageMu.Unlock()
	t.Cleanup(func() {
		storageMu.Lock()
		customStorage = previous
		storageMu.Unlock()
	})
}

func requireStorageLockReleased(t *testing.T, dir string) {
	t.Helper()
	release, err := tryAcquireWatchlistLock(dir)
	require.NoError(t, err, "the storage lock must be released after the helper returns")
	release()
}

func TestStorageLockHelpersRunUnderLock(t *testing.T) {
	dir := t.TempDir()
	useStorageBaseDir(t, dir)
	lockPath := filepath.Join(dir, ".watchlist.lock")

	value := withStorageLock(func() string {
		require.FileExists(t, lockPath, "the callback must run while the lock is held")
		return "locked"
	})
	require.Equal(t, "locked", value)
	requireStorageLockReleased(t, dir)

	count, label := withStorageLock2(func() (int, string) { return 3, "two" })
	require.Equal(t, 3, count)
	require.Equal(t, "two", label)
	requireStorageLockReleased(t, dir)

	got, err := withStorageLockErr(func() (int, error) { return 7, nil })
	require.NoError(t, err)
	require.Equal(t, 7, got)

	sentinel := errors.New("callback failed")
	got, err = withStorageLockErr(func() (int, error) { return 0, sentinel })
	require.ErrorIs(t, err, sentinel)
	require.Zero(t, got)
	requireStorageLockReleased(t, dir)

	ran := false
	doWithStorageLock(func() { ran = true })
	require.True(t, ran)
	requireStorageLockReleased(t, dir)
}

func TestStorageLockHelpersSkipCallbackWhenLockUnavailable(t *testing.T) {
	root := t.TempDir()
	blocked := filepath.Join(root, "not-a-directory")
	require.NoError(t, os.WriteFile(blocked, []byte("x"), 0o644))
	useStorageBaseDir(t, blocked)

	called := false
	require.Empty(t, withStorageLock(func() string { called = true; return "value" }))
	require.False(t, called)

	number, label := withStorageLock2(func() (int, string) { called = true; return 1, "value" })
	require.Zero(t, number)
	require.Empty(t, label)
	require.False(t, called)

	got, err := withStorageLockErr(func() (string, error) { called = true; return "value", nil })
	require.Empty(t, got)
	require.ErrorIs(t, err, errStorageUnlocked)
	require.False(t, called)

	doWithStorageLock(func() { called = true })
	require.False(t, called)
}
