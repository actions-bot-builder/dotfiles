package protection

import (
	"context"
	"encoding/json"
	"os"
	"path/filepath"
	"syscall"
	"testing"
	"time"

	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray"
	"github.com/stretchr/testify/require"
	"golang.org/x/sys/unix"
)

func writeMarkers(t *testing.T, path string, folders []string) {
	t.Helper()
	data, err := jsonMarshal(folders)
	require.NoError(t, err)
	require.NoError(t, omnitray.WriteFileAtomic(path, data, 0o600))
}

func jsonMarshal(value any) ([]byte, error) {
	data, err := json.Marshal(value)
	if err != nil {
		return nil, err
	}
	return append(data, '\n'), nil
}

func newTestManager(t *testing.T, marker, stateDir string) *Manager {
	t.Helper()
	manager := NewManager(Options{
		StateDir:           stateDir,
		MarkerFiles:        []string{marker},
		TempSuffix:         ".!qB",
		ReconcileInterval:  time.Hour,
		DisableMarkerWatch: true,
	})
	t.Cleanup(manager.Close)
	return manager
}

func createMediaFolders(t *testing.T) (root, folder string) {
	t.Helper()
	root = t.TempDir()
	folder = filepath.Join(root, "media")
	require.NoError(t, os.MkdirAll(folder, 0o750))
	require.NoError(t, os.WriteFile(filepath.Join(folder, "Movie.mkv"), []byte("movie-content"), 0o640))
	require.NoError(t, os.WriteFile(filepath.Join(folder, "Movie.srt"), []byte("subtitle"), 0o644))
	require.NoError(t, os.WriteFile(filepath.Join(folder, "Download.mkv.!qB"), []byte("partial"), 0o600))
	require.NoError(t, os.Mkdir(filepath.Join(folder, "empty"), 0o755))
	require.NoError(t, os.Mkdir(filepath.Join(folder, "Season 1"), 0o755))
	require.NoError(t, os.WriteFile(filepath.Join(folder, "Season 1", "Episode.mkv"), []byte("episode"), 0o644))
	require.NoError(t, unix.Setxattr(filepath.Join(folder, "Movie.mkv"), "user.test", []byte("kept"), 0))
	return root, folder
}

func requireProtected(t *testing.T, manager *Manager, folder string) {
	t.Helper()
	require.NoError(t, manager.Recover(context.Background()))
	status := manager.Status()
	require.Len(t, status.Folders, 1)
	require.Equal(t, folder, status.Folders[0].CanonicalPath)
	require.True(t, status.Folders[0].Protected, "last error: %s", status.Folders[0].LastError)
	require.Equal(t, StateProtected, status.Folders[0].State)
	require.Equal(t, 1, status.ProtectedCount)
}

func TestProtectedFolderFUSEPolicyAndQRBitExceptions(t *testing.T) {
	root, folder := createMediaFolders(t)
	marker := filepath.Join(root, "marked_folders.json")
	writeMarkers(t, marker, []string{folder})
	manager := newTestManager(t, marker, filepath.Join(root, "state"))
	requireProtected(t, manager, folder)

	require.NoError(t, os.WriteFile(filepath.Join(folder, "new.txt"), []byte("created"), 0o644))
	moviePath := filepath.Join(folder, "Movie.mkv")
	require.ErrorIs(t, os.Remove(moviePath), syscall.EPERM)
	require.ErrorIs(t, os.Remove(filepath.Join(folder, "Movie.srt")), syscall.EPERM)
	require.ErrorIs(t, os.Remove(filepath.Join(folder, "Season 1", "Episode.mkv")), syscall.EPERM)
	require.NoError(t, os.Remove(filepath.Join(folder, "Download.mkv.!qB")))
	require.FileExists(t, filepath.Join(folder, "Movie.mkv"))

	// Existing files stay readable and writable, and metadata/xattrs survive.
	data, err := os.ReadFile(moviePath)
	require.NoError(t, err)
	require.Equal(t, "movie-content", string(data))
	xattr := make([]byte, 16)
	size, err := unix.Getxattr(moviePath, "user.test", xattr)
	require.NoError(t, err)
	require.Equal(t, "kept", string(xattr[:size]))
	require.NoError(t, os.WriteFile(filepath.Join(folder, "Movie.srt"), []byte("subtitle updated"), 0o644))

	// Ordinary rename and directory rename are denied.
	require.ErrorIs(t, os.Rename(moviePath, filepath.Join(folder, "Renamed.mkv")), syscall.EPERM)
	require.ErrorIs(t, os.Rename(filepath.Join(folder, "Season 1"), filepath.Join(folder, "Season 2")), syscall.EPERM)
	require.FileExists(t, filepath.Join(folder, "Season 1", "Episode.mkv"))

	// qBittorrent completion rename succeeds only when the destination is absent.
	require.NoError(t, os.WriteFile(filepath.Join(folder, "Completed.mkv.!qB"), []byte("done"), 0o600))
	require.NoError(t, os.Rename(filepath.Join(folder, "Completed.mkv.!qB"), filepath.Join(folder, "Completed.mkv")))
	require.FileExists(t, filepath.Join(folder, "Completed.mkv"))

	require.NoError(t, os.WriteFile(filepath.Join(folder, "Overwrite.mkv"), []byte("existing"), 0o644))
	require.NoError(t, os.WriteFile(filepath.Join(folder, "Overwrite.mkv.!qB"), []byte("new"), 0o644))
	require.ErrorIs(t, os.Rename(filepath.Join(folder, "Overwrite.mkv.!qB"), filepath.Join(folder, "Overwrite.mkv")), syscall.EPERM)
	require.FileExists(t, filepath.Join(folder, "Overwrite.mkv"))
	require.FileExists(t, filepath.Join(folder, "Overwrite.mkv.!qB"))

	// renameat2 exchange is denied even for temporary names.
	require.NoError(t, os.WriteFile(filepath.Join(folder, "Exchange.!qB"), []byte("temp"), 0o644))
	err = unix.Renameat2(unix.AT_FDCWD, filepath.Join(folder, "Exchange.!qB"), unix.AT_FDCWD, moviePath, unix.RENAME_EXCHANGE)
	require.ErrorIs(t, err, syscall.EPERM)

	// Empty child directories may be removed, but non-empty ones stay.
	require.NoError(t, os.Remove(filepath.Join(folder, "empty")))
	require.Error(t, os.Remove(filepath.Join(folder, "Season 1")))
	require.ErrorIs(t, os.Remove(filepath.Join(folder, "Season 1", "Episode.mkv")), syscall.EPERM)

	// Hard-link creation is denied.
	require.ErrorIs(t, os.Link(moviePath, filepath.Join(folder, "Hard.mkv")), syscall.EPERM)

	// A symlink ending in the temporary suffix is not a qBittorrent temp file.
	require.NoError(t, os.Symlink("Movie.mkv", filepath.Join(folder, "Link.mkv.!qB")))
	require.ErrorIs(t, os.Remove(filepath.Join(folder, "Link.mkv.!qB")), syscall.EPERM)
	require.ErrorIs(t, os.Remove(filepath.Join(folder, "Link.mkv.!qB")), syscall.EPERM)

	status := manager.Status()
	require.Positive(t, status.BlockedOperations)
	require.NotNil(t, status.LastBlocked)
}

func TestProtectedFolderFailClosedAndRestartRecovery(t *testing.T) {
	root, folder := createMediaFolders(t)
	marker := filepath.Join(root, "marked_folders.json")
	writeMarkers(t, marker, []string{folder})
	state := filepath.Join(root, "state")
	first := newTestManager(t, marker, state)
	requireProtected(t, first, folder)

	registry := LoadRegistry(RegistryPath(state))
	require.Len(t, registry.Folders, 1)
	var backing string
	for _, record := range registry.Folders {
		backing = record.BackingPath
	}
	require.NotEmpty(t, backing)
	require.DirExists(t, backing)
	require.FileExists(t, filepath.Join(backing, "Movie.mkv"))

	// Stopping the service unmounts FUSE but leaves the backing hidden: the
	// original path is an empty directory, never an unprotected media folder.
	first.Close()
	entries, err := os.ReadDir(folder)
	require.NoError(t, err)
	require.Empty(t, entries)
	require.FileExists(t, filepath.Join(backing, "Movie.mkv"))

	second := newTestManager(t, marker, state)
	requireProtected(t, second, folder)
	data, err := os.ReadFile(filepath.Join(folder, "Movie.mkv"))
	require.NoError(t, err)
	require.Equal(t, "movie-content", string(data))
}

func TestProtectedFolderStickyUnprotectAndAuthorizedDelete(t *testing.T) {
	root, folder := createMediaFolders(t)
	marker := filepath.Join(root, "marked_folders.json")
	writeMarkers(t, marker, []string{folder})
	manager := newTestManager(t, marker, filepath.Join(root, "state"))
	requireProtected(t, manager, folder)

	// Authorized deletion validates every selection before deleting anything.
	require.ErrorIs(t, manager.DeleteAuthorized([]string{filepath.Join(folder, "Movie.mkv")}, false), ErrConfirmRequired)
	outside := filepath.Join(root, "outside.txt")
	require.NoError(t, os.WriteFile(outside, []byte("outside"), 0o644))
	require.ErrorIs(t, manager.DeleteAuthorized([]string{outside}, true), ErrNotProtectedPath)
	require.ErrorIs(t, manager.DeleteAuthorized([]string{folder}, true), ErrNotProtectedPath)
	require.FileExists(t, filepath.Join(folder, "Movie.mkv"))
	require.NoError(t, manager.DeleteAuthorized([]string{
		filepath.Join(folder, "Movie.mkv"),
		filepath.Join(folder, "Season 1"),
	}, true))
	require.NoFileExists(t, filepath.Join(folder, "Movie.mkv"))
	require.NoDirExists(t, filepath.Join(folder, "Season 1"))
	require.FileExists(t, filepath.Join(folder, "Movie.srt"))

	// Removing a marker does not remove protection (sticky).
	writeMarkers(t, marker, []string{})
	require.NoError(t, manager.Reconcile(context.Background()))
	require.True(t, manager.Status().Folders[0].Protected)
	require.ErrorIs(t, os.Remove(filepath.Join(folder, "Movie.srt")), syscall.EPERM)

	// Explicit unprotect restores the folder and suppresses the still-present marker.
	writeMarkers(t, marker, []string{folder})
	require.NoError(t, manager.Unprotect(context.Background(), folder))
	require.FileExists(t, filepath.Join(folder, "Movie.srt"))
	require.NoError(t, os.WriteFile(filepath.Join(folder, "Unprotected.txt"), []byte("ok"), 0o644))
	require.NoError(t, os.Remove(filepath.Join(folder, "Unprotected.txt")))
	require.NoError(t, manager.Reconcile(context.Background()))
	status := manager.Status()
	require.Len(t, status.Folders, 1)
	require.False(t, status.Folders[0].Protected)
	require.Equal(t, StateUnprotected, status.Folders[0].State)

	// Manual re-protect clears the suppression; unprotect after marker removal
	// removes the registry record entirely.
	require.NoError(t, manager.Protect(context.Background(), folder))
	require.True(t, manager.Status().Folders[0].Protected)
	require.ErrorIs(t, os.Remove(filepath.Join(folder, "Movie.srt")), syscall.EPERM)
	writeMarkers(t, marker, []string{})
	require.NoError(t, manager.Unprotect(context.Background(), folder))
	require.NoError(t, manager.Reconcile(context.Background()))
	require.Empty(t, manager.List())
}

func TestManualProtectionWithoutMarkers(t *testing.T) {
	root, folder := createMediaFolders(t)
	marker := filepath.Join(root, "marked_folders.json")
	manager := newTestManager(t, marker, filepath.Join(root, "state"))
	require.NoError(t, manager.Protect(context.Background(), folder))
	status := manager.Status()
	require.Len(t, status.Folders, 1)
	require.Equal(t, SourceManual, status.Folders[0].Source)
	require.True(t, status.Folders[0].Protected)
	require.ErrorIs(t, os.Remove(filepath.Join(folder, "Movie.mkv")), syscall.EPERM)

	require.NoError(t, manager.Unprotect(context.Background(), folder))
	require.FileExists(t, filepath.Join(folder, "Movie.mkv"))
	require.Empty(t, manager.List())
}

func TestNestedProtectedFoldersInheritAndActivateOnParentUnprotect(t *testing.T) {
	root := t.TempDir()
	parent := filepath.Join(root, "library")
	child := filepath.Join(parent, "series")
	require.NoError(t, os.MkdirAll(child, 0o755))
	require.NoError(t, os.WriteFile(filepath.Join(child, "episode.mkv"), []byte("episode"), 0o644))
	marker := filepath.Join(root, "marked_folders.json")
	writeMarkers(t, marker, []string{parent, child})
	manager := newTestManager(t, marker, filepath.Join(root, "state"))
	require.NoError(t, manager.Recover(context.Background()))
	status := manager.Status()
	require.Len(t, status.Folders, 2)
	byPath := map[string]FolderView{}
	for _, folder := range status.Folders {
		byPath[folder.CanonicalPath] = folder
	}
	require.Equal(t, StateProtected, byPath[parent].State)
	require.True(t, byPath[parent].Protected)
	require.Equal(t, StateInherited, byPath[child].State)
	require.True(t, byPath[child].Protected)
	require.ErrorIs(t, os.Remove(filepath.Join(child, "episode.mkv")), syscall.EPERM)

	require.NoError(t, manager.Unprotect(context.Background(), parent))
	// Parent is suppressed; the still-marked child becomes its own mount.
	require.NoError(t, manager.Recover(context.Background()))
	status = manager.Status()
	byPath = map[string]FolderView{}
	for _, folder := range status.Folders {
		byPath[folder.CanonicalPath] = folder
	}
	require.Equal(t, StateUnprotected, byPath[parent].State)
	require.False(t, byPath[parent].Protected)
	require.Equal(t, StateProtected, byPath[child].State)
	require.True(t, byPath[child].Protected)
	require.ErrorIs(t, os.Remove(filepath.Join(child, "episode.mkv")), syscall.EPERM)
}

func TestActiveHandlesAreDetected(t *testing.T) {
	_, folder := createMediaFolders(t)
	handle, err := os.Open(filepath.Join(folder, "Movie.mkv"))
	require.NoError(t, err)
	t.Cleanup(func() { _ = handle.Close() })

	found := ActiveHandlesUnder(folder, -1)
	require.NotEmpty(t, found)

	// A process whose cwd is the protected root itself holds a directory
	// reference that would bypass a newly mounted FUSE layer.
	require.NoError(t, handle.Close())
	t.Chdir(folder)
	found = ActiveHandlesUnder(folder, -1)
	require.NotEmpty(t, found)
	foundAtRoot := false
	for _, use := range found {
		if use.PID == os.Getpid() && use.Path == folder {
			foundAtRoot = true
			break
		}
	}
	require.True(t, foundAtRoot)
	selfExcluded := ActiveHandlesUnder(folder, os.Getpid())
	require.Empty(t, selfExcluded)
}

func TestMissingMarkedFoldersAreIgnored(t *testing.T) {
	root, folder := createMediaFolders(t)
	missing := filepath.Join(root, "missing")
	marker := filepath.Join(root, "marked_folders.json")
	writeMarkers(t, marker, []string{missing})
	manager := newTestManager(t, marker, filepath.Join(root, "state"))
	require.NoError(t, manager.Recover(context.Background()))
	status := manager.Status()
	require.Empty(t, status.Folders)
	require.False(t, status.Degraded)

	// A missing entry is skipped without hiding protection of existing ones.
	writeMarkers(t, marker, []string{missing, folder})
	requireProtected(t, manager, folder)

	// Once the missing folder exists, the marker protects it as well.
	require.NoError(t, os.Mkdir(missing, 0o755))
	require.NoError(t, os.WriteFile(filepath.Join(missing, "episode.mkv"), []byte("episode"), 0o644))
	require.NoError(t, manager.Recover(context.Background()))
	status = manager.Status()
	require.Len(t, status.Folders, 2)
	byPath := map[string]FolderView{}
	for _, view := range status.Folders {
		byPath[view.CanonicalPath] = view
	}
	require.True(t, byPath[missing].Protected)
	require.NoError(t, manager.Unprotect(context.Background(), missing))
	require.NoError(t, manager.Unprotect(context.Background(), folder))
}

func TestMarkerWatcherActivatesFolder(t *testing.T) {
	root, folder := createMediaFolders(t)
	marker := filepath.Join(root, "marked_folders.json")
	writeMarkers(t, marker, []string{})
	manager := NewManager(Options{
		StateDir:          filepath.Join(root, "state"),
		MarkerFiles:       []string{marker},
		TempSuffix:        ".!qB",
		ReconcileInterval: time.Hour,
	})
	ctx, cancel := context.WithCancel(context.Background())
	done := make(chan struct{})
	go func() {
		defer close(done)
		manager.Run(ctx)
	}()
	t.Cleanup(func() {
		cancel()
		<-done
	})
	require.Empty(t, manager.List())

	writeMarkers(t, marker, []string{folder})
	require.Eventually(t, func() bool {
		status := manager.Status()
		return len(status.Folders) == 1 && status.Folders[0].Protected
	}, 10*time.Second, 20*time.Millisecond)
	cancel()
	<-done
	writeMarkers(t, marker, []string{})
}
