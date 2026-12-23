package history

import (
	"os"
	"path/filepath"
	"testing"
	"time"

	"github.com/stretchr/testify/require"
)

func TestPublishStagedCommitsAndConsumesTransferFile(t *testing.T) {
	root := t.TempDir()
	stage, err := NewStagingFile(root)
	require.NoError(t, err)
	require.NoError(t, os.WriteFile(stage, []byte("remote version"), 0o640))

	archive, err := PublishStaged(root, "Artist/Album/song.mp3", stage)
	require.NoError(t, err)
	require.NoFileExists(t, stage)
	require.Equal(t, filepath.Join(root, DirectoryName, "Artist", "Album"), filepath.Dir(archive))
	contents, err := os.ReadFile(archive)
	require.NoError(t, err)
	require.Equal(t, []byte("remote version"), contents)
	info, err := os.Stat(archive)
	require.NoError(t, err)
	require.Equal(t, os.FileMode(0o600), info.Mode().Perm())
}

func TestRemoveStaleStagingLeavesUnknownFilesAndDirectories(t *testing.T) {
	root := t.TempDir()
	stage, err := NewStagingFile(root)
	require.NoError(t, err)
	unknown := filepath.Join(root, DirectoryName, stagingDirectory, "notes.txt")
	require.NoError(t, os.WriteFile(unknown, []byte("keep"), 0o600))
	unknownDir := filepath.Join(root, DirectoryName, stagingDirectory, "nested")
	require.NoError(t, os.Mkdir(unknownDir, 0o700))

	require.NoError(t, RemoveStaleStaging(root))
	require.NoFileExists(t, stage)
	require.FileExists(t, unknown)
	require.DirExists(t, unknownDir)
}

func TestRemoveStaleStagingRemovesAbandonedDownloadDirectories(t *testing.T) {
	root := t.TempDir()
	downloadDir, err := NewStore(root, "").NewDownloadDirectory()
	require.NoError(t, err)
	require.NoError(t, os.WriteFile(filepath.Join(downloadDir, "song.mp3"), []byte("partial"), 0o600))

	require.NoError(t, RemoveStaleStaging(root))
	require.NoDirExists(t, downloadDir, "a batch that never finished is abandoned transfer data")
}

func TestPruneDoesNotRemoveStagingFiles(t *testing.T) {
	root := t.TempDir()
	stage, err := NewStagingFile(root)
	require.NoError(t, err)
	require.NoError(t, os.WriteFile(stage, []byte("in progress"), 0o600))

	_, err = Prune(root, 7*24*time.Hour, time.Now().Add(10*24*time.Hour))
	require.NoError(t, err)
	require.FileExists(t, stage)
	require.DirExists(t, filepath.Join(root, DirectoryName, stagingDirectory))
}
