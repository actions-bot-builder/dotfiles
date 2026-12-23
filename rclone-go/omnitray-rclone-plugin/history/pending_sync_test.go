package history

import (
	"fmt"
	"os"
	"path/filepath"
	"sync"
	"testing"

	"github.com/stretchr/testify/require"
)

func TestPendingSyncMarkerTracksAndAcknowledgesRecoveryPaths(t *testing.T) {
	root := t.TempDir()
	for _, relative := range []string{"Artist/Album/first.mp3", "Artist/second.mp3"} {
		require.NoError(t, MarkPendingSync(root, relative))
	}
	// Marking the same recovery twice is idempotent.
	require.NoError(t, MarkPendingSync(root, "Artist/Album/first.mp3"))

	paths, err := PendingSyncPaths(root)
	require.NoError(t, err)
	require.Equal(t, []string{"Artist/Album/first.mp3", "Artist/second.mp3"}, paths)

	require.NoError(t, AcknowledgePendingSync(root, []string{"Artist/Album/first.mp3"}))
	paths, err = PendingSyncPaths(root)
	require.NoError(t, err)
	require.Equal(t, []string{"Artist/second.mp3"}, paths)

	require.NoError(t, AcknowledgePendingSync(root, []string{"Artist/second.mp3"}))
	paths, err = PendingSyncPaths(root)
	require.NoError(t, err)
	require.Empty(t, paths)
	require.NoFileExists(t, filepath.Join(root, DirectoryName, pendingSyncName))
}

func TestPendingSyncRejectsInvalidAndCorruptPaths(t *testing.T) {
	root := t.TempDir()
	for _, relative := range []string{"../outside.mp3", ".history/song.mp3", "/absolute.mp3"} {
		t.Run(relative, func(t *testing.T) {
			require.Error(t, MarkPendingSync(root, relative))
		})
	}

	marker := filepath.Join(root, DirectoryName, pendingSyncName)
	require.NoError(t, os.MkdirAll(filepath.Dir(marker), 0o700))
	require.NoError(t, os.WriteFile(marker, []byte(`["../outside.mp3"]`), 0o600))
	_, err := PendingSyncPaths(root)
	require.Error(t, err, "invalid persisted paths must prevent bisync from proceeding without protection")
}

func TestPendingRemoteChangeMarkersAreSeparateFromRecoveryIntents(t *testing.T) {
	root := t.TempDir()
	path := "Artist/Album/song.mp3"
	require.NoError(t, MarkPendingRemoteChange(root, path))

	recovery, err := PendingSyncPaths(root)
	require.NoError(t, err)
	require.Empty(t, recovery)
	remoteChanges, err := PendingRemoteChangePaths(root)
	require.NoError(t, err)
	require.Equal(t, []string{path}, remoteChanges)

	captured, err := PendingRemoteChanges(root)
	require.NoError(t, err)
	require.Equal(t, map[string]uint64{path: 1}, captured)
	require.NoError(t, AcknowledgePendingRemoteChanges(root, captured))
	remoteChanges, err = PendingRemoteChangePaths(root)
	require.NoError(t, err)
	require.Empty(t, remoteChanges)
	require.NoFileExists(t, filepath.Join(root, DirectoryName, pendingRemoteChangeName))
}

func TestConcurrentRemoteChangeMarkersMergeWithoutLoss(t *testing.T) {
	root := t.TempDir()
	const count = 16
	start := make(chan struct{})
	errs := make(chan error, count)
	var workers sync.WaitGroup
	for index := range count {
		workers.Add(1)
		go func(index int) {
			defer workers.Done()
			<-start
			errs <- MarkPendingRemoteChange(root, fmt.Sprintf("Artist/song-%02d.mp3", index))
		}(index)
	}
	close(start)
	workers.Wait()
	close(errs)
	for err := range errs {
		require.NoError(t, err)
	}

	paths, err := PendingRemoteChangePaths(root)
	require.NoError(t, err)
	require.Len(t, paths, count)
}

func TestAcknowledgingCapturedRemoteChangesKeepsLaterMarks(t *testing.T) {
	root := t.TempDir()
	require.NoError(t, MarkPendingRemoteChange(root, "Artist/first.mp3"))

	captured, err := PendingRemoteChanges(root)
	require.NoError(t, err)
	require.Equal(t, map[string]uint64{"Artist/first.mp3": 1}, captured)

	require.NoError(t, MarkPendingRemoteChange(root, "Artist/second.mp3"))
	require.NoError(t, AcknowledgePendingRemoteChanges(root, captured))

	paths, err := PendingRemoteChangePaths(root)
	require.NoError(t, err)
	require.Equal(t, []string{"Artist/second.mp3"}, paths)
}

func TestAcknowledgingCapturedRemoteChangeKeepsNewerGenerationForSamePath(t *testing.T) {
	root := t.TempDir()
	path := "Artist/song.mp3"
	require.NoError(t, MarkPendingRemoteChange(root, path))

	captured, err := PendingRemoteChanges(root)
	require.NoError(t, err)
	require.Equal(t, map[string]uint64{path: 1}, captured)

	// The same path can change again after the sync captured generation 1.
	require.NoError(t, MarkPendingRemoteChange(root, path))
	require.NoError(t, AcknowledgePendingRemoteChanges(root, captured))

	remaining, err := PendingRemoteChanges(root)
	require.NoError(t, err)
	require.Equal(t, map[string]uint64{path: 2}, remaining)
}

func TestPendingRemoteChangeMigratesLegacyPathArray(t *testing.T) {
	root := t.TempDir()
	marker := filepath.Join(root, DirectoryName, pendingRemoteChangeName)
	require.NoError(t, os.MkdirAll(filepath.Dir(marker), 0o700))
	require.NoError(t, os.WriteFile(marker, []byte(`["Artist/song.mp3"]`), 0o600))

	captured, err := PendingRemoteChanges(root)
	require.NoError(t, err)
	require.Equal(t, map[string]uint64{"Artist/song.mp3": 1}, captured)

	require.NoError(t, MarkPendingRemoteChange(root, "Artist/song.mp3"))
	require.NoError(t, AcknowledgePendingRemoteChanges(root, captured))

	remaining, err := PendingRemoteChanges(root)
	require.NoError(t, err)
	require.Equal(t, map[string]uint64{"Artist/song.mp3": 2}, remaining)
}
