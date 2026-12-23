package history

import (
	"os"
	"path/filepath"
	"testing"
	"time"

	"github.com/stretchr/testify/require"
)

func TestStoreDirectoryAndExclusionsTable(t *testing.T) {
	root := t.TempDir()
	outside := filepath.Join(t.TempDir(), "Music.history")
	tests := []struct {
		name             string
		directory        string
		wantExport       string
		wantExcludedDirs []string
	}{
		{
			name:             "default directory",
			wantExport:       DirectoryName,
			wantExcludedDirs: []string{DirectoryName},
		},
		{
			name:             "custom directory inside synchronization root",
			directory:        filepath.Join(root, "Music.history"),
			wantExport:       "Music.history",
			wantExcludedDirs: []string{DirectoryName, "Music.history"},
		},
		{
			name:             "custom directory nested in default history stays covered by default exclusion",
			directory:        filepath.Join(root, DirectoryName, "secondary"),
			wantExport:       filepath.ToSlash(filepath.Join(DirectoryName, "secondary")),
			wantExcludedDirs: []string{DirectoryName},
		},
		{
			name:             "custom directory outside synchronization root",
			directory:        outside,
			wantExport:       outside,
			wantExcludedDirs: []string{DirectoryName},
		},
	}
	for _, test := range tests {
		t.Run(test.name, func(t *testing.T) {
			store := NewStore(root, test.directory)
			gotExport, err := store.DirectoryForExport()
			require.NoError(t, err)
			require.Equal(t, test.wantExport, gotExport)

			directories, err := store.ExcludedDirectories()
			require.NoError(t, err)
			require.Equal(t, test.wantExcludedDirs, directories)

			patterns, err := store.ExcludePatterns()
			require.NoError(t, err)
			wantPatterns := make([]string, 0, len(test.wantExcludedDirs))
			for _, directory := range test.wantExcludedDirs {
				wantPatterns = append(wantPatterns, "/"+directory+"/**")
			}
			require.Equal(t, wantPatterns, patterns)
		})
	}
}

func TestStoreCreatesCustomDirectoryAndUsesItForRecoveryAndPruning(t *testing.T) {
	root := t.TempDir()
	historyParent := filepath.Join(t.TempDir(), "external", "disk")
	historyDirectory := filepath.Join(historyParent, "Music.history")
	store := NewStore(root, historyDirectory)
	require.NoError(t, store.Ensure())
	require.DirExists(t, historyDirectory)

	relative := filepath.Join("Artist", "Album", "song.mp3")
	live := filepath.Join(root, relative)
	require.NoError(t, os.MkdirAll(filepath.Dir(live), 0o755))
	require.NoError(t, os.WriteFile(live, []byte("old version"), 0o644))

	selectedPath, err := store.Archive(relative)
	require.NoError(t, err)
	require.Equal(t, filepath.Join(historyDirectory, filepath.Dir(relative)), filepath.Dir(selectedPath))
	_, selectedAt, ok := ParseArchiveName(filepath.Base(selectedPath))
	require.True(t, ok)
	require.NoError(t, os.WriteFile(live, []byte("current version"), 0o644))

	noOp, err := store.Restore(relative, selectedAt.UnixNano())
	require.NoError(t, err)
	require.False(t, noOp)
	contents, err := os.ReadFile(live)
	require.NoError(t, err)
	require.Equal(t, []byte("old version"), contents)

	versions, err := store.ListVersions(relative)
	require.NoError(t, err)
	require.Len(t, versions, 2, "restore archives the displaced live contents beside the selected version")
	defaultVersions, err := ListVersions(root, relative)
	require.NoError(t, err)
	require.Empty(t, defaultVersions, "custom history does not silently continue writing under the sync root")

	pending, err := store.PendingSyncPaths()
	require.NoError(t, err)
	require.Equal(t, []string{relative}, pending)
	require.FileExists(t, filepath.Join(historyDirectory, pendingSyncName))

	oldEpoch := time.Now().Add(-8 * 24 * time.Hour).UnixNano()
	oldName, err := ArchiveName(filepath.Base(relative), oldEpoch)
	require.NoError(t, err)
	oldPath := filepath.Join(historyDirectory, filepath.Dir(relative), oldName)
	require.NoError(t, os.WriteFile(oldPath, []byte("expired"), 0o600))
	removed, err := store.Prune(7*24*time.Hour, time.Now())
	require.NoError(t, err)
	require.Equal(t, 1, removed)
	require.NoFileExists(t, oldPath)
}

func TestStoreRejectsHistoryDirectoryThatAliasesTheSyncRoot(t *testing.T) {
	root := t.TempDir()
	store := NewStore(root, root)
	require.Error(t, store.Ensure())
	patterns, err := store.ExcludePatterns()
	require.Error(t, err)
	require.Empty(t, patterns)
}
