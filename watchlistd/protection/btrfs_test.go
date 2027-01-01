package protection

import (
	"context"
	"os"
	"os/exec"
	"path/filepath"
	"syscall"
	"testing"

	"github.com/stretchr/testify/require"
	"golang.org/x/sys/unix"
)

// TestBtrfsSubvolumeProtectionLifecycle verifies that a marked folder which is
// itself a Btrfs subvolume can be hidden behind FUSE, restored intact, and
// retains its subvolume identity and contents.
func TestBtrfsSubvolumeProtectionLifecycle(t *testing.T) {
	root := t.TempDir()
	var fsStat unix.Statfs_t
	require.NoError(t, unix.Statfs(root, &fsStat))
	if fsStat.Type != unix.BTRFS_SUPER_MAGIC {
		t.Skipf("temporary directory is not on Btrfs (type %#x)", fsStat.Type)
	}
	btrfs, err := exec.LookPath("btrfs")
	if err != nil {
		t.Skip("btrfs command not installed")
	}

	folder := filepath.Join(root, "media")
	if output, createErr := exec.CommandContext(context.Background(), btrfs, "subvolume", "create", folder).CombinedOutput(); createErr != nil {
		t.Skipf("btrfs subvolume create unavailable in this environment: %v: %s", createErr, output)
	}
	require.NoError(t, os.WriteFile(filepath.Join(folder, "Movie.mkv"), []byte("movie-content"), 0o640))
	require.NoError(t, os.WriteFile(filepath.Join(folder, "Download.mkv.!qB"), []byte("partial"), 0o600))
	require.NoError(t, os.WriteFile(filepath.Join(folder, "DeleteMe.mkv"), []byte("delete-me"), 0o640))
	var before syscall.Stat_t
	require.NoError(t, syscall.Lstat(folder, &before))

	marker := filepath.Join(root, "marked_folders.json")
	writeMarkers(t, marker, []string{folder})
	manager := newTestManager(t, marker, filepath.Join(root, "state"))
	requireProtected(t, manager, folder)

	moviePath := filepath.Join(folder, "Movie.mkv")
	data, err := os.ReadFile(moviePath)
	require.NoError(t, err)
	require.Equal(t, "movie-content", string(data))
	require.NoError(t, os.WriteFile(filepath.Join(folder, "new.txt"), []byte("created"), 0o644))
	require.NoError(t, os.WriteFile(moviePath, []byte("updated"), 0o640))
	require.ErrorIs(t, os.Remove(moviePath), syscall.EPERM)
	require.NoError(t, os.Remove(filepath.Join(folder, "Download.mkv.!qB")))
	require.NoError(t, os.WriteFile(filepath.Join(folder, "Partial.mkv.!qB"), []byte("partial"), 0o600))
	require.NoError(t, os.Remove(filepath.Join(folder, "Partial.mkv.!qB")))
	require.NoError(t, os.WriteFile(filepath.Join(folder, "Completed.mkv.!qB"), []byte("done"), 0o600))
	require.NoError(t, os.Rename(filepath.Join(folder, "Completed.mkv.!qB"), filepath.Join(folder, "Completed.mkv")))
	require.FileExists(t, filepath.Join(folder, "Completed.mkv"))

	require.NoError(t, manager.DeleteAuthorized([]string{filepath.Join(folder, "DeleteMe.mkv")}, true))
	require.NoFileExists(t, filepath.Join(folder, "DeleteMe.mkv"))

	require.NoError(t, manager.Unprotect(context.Background(), folder))
	require.NoFileExists(t, filepath.Join(folder, "DeleteMe.mkv"))
	require.FileExists(t, moviePath)
	require.FileExists(t, filepath.Join(folder, "Completed.mkv"))
	var after syscall.Stat_t
	require.NoError(t, syscall.Lstat(folder, &after))
	require.Equal(t, before.Dev, after.Dev)
	require.Equal(t, before.Ino, after.Ino)
	require.NoError(t, os.WriteFile(filepath.Join(folder, "Unprotected.txt"), []byte("ok"), 0o644))
	require.NoError(t, os.Remove(filepath.Join(folder, "Unprotected.txt")))
}
