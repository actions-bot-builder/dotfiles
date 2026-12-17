package watchlist

import (
	"os"
	"path/filepath"
	"strings"
	"testing"

	"github.com/stretchr/testify/require"
)

// A playlist is one file under playlists/, so the interesting behaviour is what
// survives on disk: the file name, the item set, and what a second edit does.

func TestPlaylistRoundTripOnOneFile(t *testing.T) {
	dir := t.TempDir()
	useTestStorage(t, dir)

	created, err := createPlaylist("  Weekend Binge  ")
	require.NoError(t, err)
	require.Equal(t, "Weekend Binge", created.Name)
	require.Empty(t, created.ItemIDs)

	path := filepath.Join(dir, "playlists", "Weekend_Binge.json")
	require.FileExists(t, path)

	updated, err := setPlaylistItems("Weekend Binge", []string{"tt1000002", "tt1000001"}, true)
	require.NoError(t, err)
	require.Equal(t, []string{"tt1000001", "tt1000002"}, updated.ItemIDs)
	require.JSONEq(t,
		`{"name":"Weekend Binge","item_ids":["tt1000001","tt1000002"]}`,
		readFile(t, path))

	// Adding an id that is already there rewrites the same set, and removal only
	// drops the id it was asked about.
	updated, err = setPlaylistItems("Weekend Binge", []string{"tt1000002", "tt1000003"}, true)
	require.NoError(t, err)
	require.Equal(t, []string{"tt1000001", "tt1000002", "tt1000003"}, updated.ItemIDs)
	updated, err = setPlaylistItems("Weekend Binge", []string{"tt1000002"}, false)
	require.NoError(t, err)
	require.Equal(t, []string{"tt1000001", "tt1000003"}, updated.ItemIDs)

	stored, err := loadPlaylists()
	require.NoError(t, err)
	require.Len(t, stored, 1)
	require.Equal(t, "Weekend Binge", stored[0].Name)
	require.Equal(t, []string{"tt1000001", "tt1000003"}, stored[0].ItemIDs)

	require.NoError(t, deletePlaylist("Weekend Binge"))
	require.NoFileExists(t, path)
	stored, err = loadPlaylists()
	require.NoError(t, err)
	require.Empty(t, stored)
}

func TestPlaylistsAreOrderedByNameAndSkipOtherFiles(t *testing.T) {
	dir := t.TempDir()
	useTestStorage(t, dir)
	require.NoError(t, os.MkdirAll(filepath.Join(dir, "playlists"), 0o755))
	require.NoError(t, os.WriteFile(filepath.Join(dir, "playlists", "notes.txt"),
		[]byte("not a playlist"), 0o644))

	for _, name := range []string{"zebra", "Alpha", "middle"} {
		_, err := createPlaylist(name)
		require.NoError(t, err)
	}

	stored, err := loadPlaylists()
	require.NoError(t, err)
	names := make([]string, 0, len(stored))
	for _, value := range stored {
		names = append(names, value.Name)
	}
	require.Equal(t, []string{"Alpha", "middle", "zebra"}, names)
}

func TestPlaylistRejectsBadNamesAndMissingFiles(t *testing.T) {
	dir := t.TempDir()
	useTestStorage(t, dir)

	for _, name := range []string{"", "   ", "a/b", `a\b`, ".."} {
		_, err := createPlaylist(name)
		require.ErrorIs(t, err, errInvalidPlaylistName, name)
	}
	require.NoDirExists(t, filepath.Join(dir, "playlists"))

	_, err := setPlaylistItems("missing", []string{"tt1000001"}, true)
	require.ErrorIs(t, err, errPlaylistNotFound)
	require.ErrorIs(t, deletePlaylist("missing"), errPlaylistNotFound)

	_, err = createPlaylist("twice")
	require.NoError(t, err)
	_, err = createPlaylist("twice")
	require.ErrorIs(t, err, errPlaylistExists)

	_, err = setPlaylistItems("twice", []string{"not a media id"}, true)
	require.ErrorIs(t, err, errInvalidPlaylistItem)
}

func TestPlaylistFilenameCollisionsCannotTargetTheOtherPlaylist(t *testing.T) {
	dir := t.TempDir()
	useTestStorage(t, dir)

	created, err := createPlaylist("Weekend Binge")
	require.NoError(t, err)

	_, err = createPlaylist("Weekend_Binge")
	require.ErrorIs(t, err, errPlaylistExists)
	_, err = setPlaylistItems("Weekend_Binge", []string{"tt1000001"}, true)
	require.ErrorIs(t, err, errPlaylistNotFound)
	require.ErrorIs(t, deletePlaylist("Weekend_Binge"), errPlaylistNotFound)

	stored, err := findPlaylist(created.Name)
	require.NoError(t, err)
	require.Empty(t, stored.ItemIDs)
	require.FileExists(t, filepath.Join(dir, "playlists", "Weekend_Binge.json"))
}

func TestPlaylistRejectsNamesWhoseEncodedFilenameExceedsFilesystemLimit(t *testing.T) {
	dir := t.TempDir()
	useTestStorage(t, dir)

	_, err := createPlaylist(strings.Repeat("🎞", playlistNameMaxRunes))
	require.ErrorIs(t, err, errInvalidPlaylistName)
	require.NoDirExists(t, filepath.Join(dir, "playlists"))
}

// A playlist names the ids it holds; a hand-written file with an id the daemon
// would never accept must not be served as if it were valid.
func TestPlaylistFileWithInvalidIDFailsToLoad(t *testing.T) {
	dir := t.TempDir()
	useTestStorage(t, dir)
	require.NoError(t, os.MkdirAll(filepath.Join(dir, "playlists"), 0o755))
	require.NoError(t, os.WriteFile(filepath.Join(dir, "playlists", "broken.json"),
		[]byte(`{"name":"broken","item_ids":["../etc"]}`), 0o644))

	_, err := loadPlaylists()
	require.Error(t, err)
	require.Contains(t, err.Error(), "broken.json")
}

func readFile(t *testing.T, path string) string {
	t.Helper()
	data, err := os.ReadFile(path)
	require.NoError(t, err)
	return string(data)
}
