package history

import (
	"context"
	"os"
	"path/filepath"
	"testing"
	"time"

	"github.com/stretchr/testify/require"
)

func TestArchiveNameParsingTable(t *testing.T) {
	tests := []struct {
		name      string
		wantName  string
		wantValid bool
	}{
		{"song.flac.1796385600123456789", "song.flac", true},
		{"song.flac.0000000000000000001", "song.flac", true},
		{"song.flac.0000000000000000000", "", false},
		{"file with spaces.1796385600123456789", "file with spaces", true},
		{"多言語.1796385600123456789", "多言語", true},
		{".profile.1796385600123456789", ".profile", true},
		{"song.flac.backup", "", false},
		{"song.flac.2024", "", false},
		{"song.flac.17963856001234567890", "", false},
		{"song.flac.0006385600123456789", "song.flac", true},
		{"song.flac.179638560012345678x", "", false},
	}
	for _, test := range tests {
		t.Run(test.name, func(t *testing.T) {
			name, _, valid := ParseArchiveName(test.name)
			require.Equal(t, test.wantValid, valid)
			if valid {
				require.Equal(t, test.wantName, name)
			}
		})
	}
}

func TestValidateRelativePathTable(t *testing.T) {
	tests := []struct {
		path string
		want bool
	}{
		{"Artist/Album/song.flac", true},
		{"dotless", true},
		{"../outside", false},
		{"/absolute/file", false},
		{".history/a.mp3", false},
		{"Artist/.history/a.mp3", true},
		{".staging/a.mp3", true},
		{"temp/.history-tmp-restore-x", false},
		{"", false},
	}
	for _, test := range tests {
		t.Run(test.path, func(t *testing.T) {
			err := ValidateRelativePath(test.path)
			require.Equal(t, test.want, err == nil)
		})
	}
}

func TestArchiveRestoreAndPrune(t *testing.T) {
	root := t.TempDir()
	relative := filepath.Join("Artist", "Album", "song.flac")
	live := filepath.Join(root, relative)
	require.NoError(t, os.MkdirAll(filepath.Dir(live), 0o755))
	require.NoError(t, os.WriteFile(live, []byte("version one"), 0o644))

	firstPath, err := Archive(root, relative)
	require.NoError(t, err)
	first, epochTime, ok := ParseArchiveName(filepath.Base(firstPath))
	require.True(t, ok)
	require.Equal(t, filepath.Base(relative), first)

	require.NoError(t, os.WriteFile(live, []byte("version two"), 0o644))
	_, err = Restore(root, relative, epochTime.UnixNano())
	require.NoError(t, err)
	contents, err := os.ReadFile(live)
	require.NoError(t, err)
	require.Equal(t, []byte("version one"), contents)
	pending, err := PendingSyncPaths(root)
	require.NoError(t, err)
	require.Equal(t, []string{relative}, pending)

	versions, err := ListVersions(root, relative)
	require.NoError(t, err)
	require.Len(t, versions, 2)
	require.Greater(t, versions[0].Epoch, versions[1].Epoch)

	removed, err := Prune(root, 7*24*time.Hour, time.Now().Add(8*24*time.Hour))
	require.NoError(t, err)
	require.Equal(t, 2, removed)
	_, err = os.Lstat(filepath.Join(root, DirectoryName, "Artist"))
	require.ErrorIs(t, err, os.ErrNotExist)
	_, err = os.Lstat(filepath.Join(root, DirectoryName))
	require.NoError(t, err, "pruning must preserve the history root")
}

func TestRestoreDoesNotReplaceLiveFileWhenSyncIntentCannotBePersisted(t *testing.T) {
	root := t.TempDir()
	relative := filepath.Join("Artist", "song.mp3")
	live := filepath.Join(root, relative)
	require.NoError(t, os.MkdirAll(filepath.Dir(live), 0o755))
	require.NoError(t, os.WriteFile(live, []byte("current"), 0o644))

	archive, err := Archive(root, relative)
	require.NoError(t, err)
	require.NoError(t, os.WriteFile(archive, []byte("selected"), 0o600))
	pendingMarker := filepath.Join(root, DirectoryName, pendingSyncName)
	require.NoError(t, os.Mkdir(pendingMarker, 0o700))
	_, archivedAt, ok := ParseArchiveName(filepath.Base(archive))
	require.True(t, ok)

	_, err = Restore(root, relative, archivedAt.UnixNano())
	require.Error(t, err)
	contents, readErr := os.ReadFile(live)
	require.NoError(t, readErr)
	require.Equal(t, []byte("current"), contents)
}

func TestRejectsPathEscapeAndSymlink(t *testing.T) {
	root := t.TempDir()
	require.Error(t, ValidateRelativePath("../escape"))
	require.Error(t, ValidateRelativePath(".history/Artist/song.mp3"))
	outside := filepath.Join(t.TempDir(), "outside")
	require.NoError(t, os.WriteFile(outside, []byte("keep"), 0o600))
	require.NoError(t, os.Symlink(filepath.Dir(outside), filepath.Join(root, "linked")))
	_, err := Archive(root, filepath.Join("linked", "outside"))
	require.Error(t, err)
}

func TestLockSerializesProcessesAndHonorsCancellation(t *testing.T) {
	t.Setenv("XDG_STATE_HOME", t.TempDir())
	root := t.TempDir()
	release, err := Lock(context.Background(), root)
	require.NoError(t, err)
	ctx, cancel := context.WithTimeout(context.Background(), 150*time.Millisecond)
	defer cancel()
	_, err = Lock(ctx, root)
	require.ErrorIs(t, err, context.DeadlineExceeded)
	release()
	releaseAgain, err := Lock(context.Background(), root)
	require.NoError(t, err)
	releaseAgain()
}

func TestLockPathCanonicalizesSymlinkedRoot(t *testing.T) {
	t.Setenv("XDG_STATE_HOME", t.TempDir())
	root := t.TempDir()
	alias := filepath.Join(t.TempDir(), "Music")
	require.NoError(t, os.Symlink(root, alias))

	require.Equal(t, LockPath(root), LockPath(alias))
	require.Contains(t, LockPath(root), os.Getenv("XDG_STATE_HOME"))
}
