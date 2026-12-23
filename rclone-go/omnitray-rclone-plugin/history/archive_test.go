package history

import (
	"os"
	"path/filepath"
	"sync"
	"testing"
	"time"

	"github.com/stretchr/testify/require"
)

func TestArchiveRejectsHistorySymlink(t *testing.T) {
	root := t.TempDir()
	outside := t.TempDir()
	require.NoError(t, os.WriteFile(filepath.Join(root, "song.mp3"), []byte("live"), 0o600))
	require.NoError(t, os.Symlink(outside, filepath.Join(root, DirectoryName)))

	_, err := Archive(root, "song.mp3")
	require.Error(t, err)
	entries, readErr := os.ReadDir(outside)
	require.NoError(t, readErr)
	require.Empty(t, entries, "history publication must not escape through a .history symlink")
}

func TestArchiveAdvancesPastExistingTimestampAfterClockRollback(t *testing.T) {
	root := t.TempDir()
	relative := filepath.Join("Artist", "Album", "song.mp3")
	live := filepath.Join(root, relative)
	require.NoError(t, os.MkdirAll(filepath.Dir(live), 0o755))
	require.NoError(t, os.WriteFile(live, []byte("new contents"), 0o644))

	futureEpoch := time.Now().Add(24 * time.Hour).UnixNano()
	archiveParent := filepath.Join(root, DirectoryName, filepath.Dir(relative))
	require.NoError(t, os.MkdirAll(archiveParent, 0o700))
	oldName, err := ArchiveName(filepath.Base(relative), futureEpoch)
	require.NoError(t, err)
	require.NoError(t, os.WriteFile(filepath.Join(archiveParent, oldName), []byte("older entry"), 0o600))

	archived, err := Archive(root, relative)
	require.NoError(t, err)
	_, gotEpoch, ok := ParseArchiveName(filepath.Base(archived))
	require.True(t, ok)
	require.Greater(t, gotEpoch.UnixNano(), futureEpoch)
}

func TestConcurrentArchivesNeverReplaceEachOther(t *testing.T) {
	root := t.TempDir()
	relative := filepath.Join("Artist", "Album", "song.mp3")
	live := filepath.Join(root, relative)
	require.NoError(t, os.MkdirAll(filepath.Dir(live), 0o755))
	require.NoError(t, os.WriteFile(live, []byte("complete contents"), 0o644))

	const workers = 16
	paths := make(chan string, workers)
	errs := make(chan error, workers)
	var wait sync.WaitGroup
	for range workers {
		wait.Add(1)
		go func() {
			defer wait.Done()
			path, err := Archive(root, relative)
			if err != nil {
				errs <- err
				return
			}
			paths <- path
		}()
	}
	wait.Wait()
	close(paths)
	close(errs)
	for err := range errs {
		require.NoError(t, err)
	}

	unique := make(map[string]struct{}, workers)
	for path := range paths {
		unique[path] = struct{}{}
		contents, err := os.ReadFile(path)
		require.NoError(t, err)
		require.Equal(t, []byte("complete contents"), contents)
	}
	require.Len(t, unique, workers)
	versions, err := ListVersions(root, relative)
	require.NoError(t, err)
	require.Len(t, versions, workers)
}
