package watchlist

import (
	"net/http"
	"os"
	"path/filepath"
	"strconv"
	"strings"
	"testing"
	"time"

	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray"
	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	history "github.com/actions-bot-builder/dotfiles/watchlistd/media/history"
	lan "github.com/actions-bot-builder/dotfiles/watchlistd/media/lan"
	storage "github.com/actions-bot-builder/dotfiles/watchlistd/storage"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
	"github.com/stretchr/testify/require"
)

func TestItemsIncludeAvailableRemoteHostsAndUpdateRevision(t *testing.T) {
	handler, base, _ := setupTestApp(t)
	id := "tt1234567"
	storage.SaveItem(core.MediaItem{ID: id, Title: "Remote Show", Type: core.MediaTypeTV})
	host, err := os.Hostname()
	require.NoError(t, err)
	dir := lan.GetAvailabilityDir(base)
	require.NoError(t, os.MkdirAll(dir, 0o755))
	snapshot := func(name, host string) {
		t.Helper()
		data, err := lan.EncodeAvailabilitySnapshot(lan.LocalAvailabilitySnapshot{
			Hostname: host, Shows: []lan.LocalShowAvailability{{ID: strings.ToUpper(id)}},
		})
		require.NoError(t, err)
		require.NoError(t, omnitray.WriteFileAtomic(filepath.Join(dir, name+".json"), data, 0o644))
	}
	snapshot("00-local", strings.ToUpper(host))
	snapshot("01", "watchlist-peer-B")
	snapshot("02", "WATCHLIST-PEER-b")
	snapshot("03", "watchlist-peer-a")

	one := do(t, handler, http.MethodGet, "/api/items/"+id, nil)
	requireStatus(t, one, http.StatusOK)
	expected := []string{"watchlist-peer-a", "watchlist-peer-B"}
	require.Equal(t, expected, decodeJSON[core.MediaItem](t, one).RemoteHosts)

	list := do(t, handler, http.MethodGet, "/api/items", nil)
	requireStatus(t, list, http.StatusOK)
	require.Equal(t, expected, decodeJSON[[]core.MediaItem](t, list)[0].RemoteHosts)
	originalRevision := list.Header().Get("X-Watchlist-Revision")

	require.NoError(t, os.Remove(filepath.Join(dir, "03.json")))
	updated := do(t, handler, http.MethodGet, "/api/items", nil)
	requireStatus(t, updated, http.StatusOK)
	require.Equal(t, []string{"watchlist-peer-B"}, decodeJSON[[]core.MediaItem](t, updated)[0].RemoteHosts)
	require.NotEqual(t, originalRevision, updated.Header().Get("X-Watchlist-Revision"))
}

func TestListUntrackedMediaFiltersClaimedTitlesHistoryAndIgnoredPaths(t *testing.T) {
	handler, base, _ := setupTestApp(t)
	root := filepath.Join(base, "series")
	put := func(name string) string {
		t.Helper()
		path := filepath.Join(root, name)
		require.NoError(t, os.MkdirAll(filepath.Dir(path), 0o755))
		require.NoError(t, os.WriteFile(path, []byte("media"), 0o644))
		return path
	}
	put("Example Series F/S01E01.mkv")
	put("[Group] Example Series F S01/S01E01.mkv")
	put("Group Pack/Example Series F/Season 1/S01E01.mkv")
	put("Fresh Download/Fresh Download S01E01.mkv")
	put("Loose Movie.mkv")
	put("Loose Movie.nfo")
	put("Partial.mkv.!qb")
	put(".hidden.mp4")
	ignored := put("Junk/episode.mkv")
	played := put("Arbitrary release/episode.mkv")
	encoding, err := core.MarshalIndent([]string{root})
	require.NoError(t, err)
	require.NoError(t, os.WriteFile(filepath.Join(base, lan.MarkedFoldersFilename), encoding, 0o644))
	require.NoError(t, os.WriteFile(filepath.Join(base, core.MymediaConfigFilename),
		[]byte(`{"untracked_ignored_folders":[`+strconv.Quote(ignored)+`]}`), 0o644))
	storage.SaveItem(core.MediaItem{ID: "tt1234567", Type: core.MediaTypeTV, Title: "Example Series F"})
	storage.SaveItem(core.MediaItem{ID: "tt1234568", Type: core.MediaTypeTV, Title: "A recorded title"})
	writeHistorySnapshotForTest(t, base, played)

	response := do(t, handler, http.MethodGet, "/api/media/untracked", nil)
	requireStatus(t, response, http.StatusOK)
	require.Equal(t, []watchlistapi.UntrackedMediaEntry{
		{Path: filepath.Join(root, "Fresh Download"), Name: "Fresh Download", Root: root},
		{Path: filepath.Join(root, "Loose Movie.mkv"), Name: "Loose Movie.mkv", Root: root, IsFile: true},
	}, decodeJSON[[]watchlistapi.UntrackedMediaEntry](t, response))
}

// A book file lives in a folder that holds no video, so the folder used to be
// listed as an untracked download even though its title is tracked as reading.
func TestListUntrackedMediaClaimsTheFolderOfATrackedBook(t *testing.T) {
	handler, base, _ := setupTestApp(t)
	root := filepath.Join(base, "library")
	book := filepath.Join(root, "Manga Pack", "Example Anime.cbz")
	require.NoError(t, os.MkdirAll(filepath.Dir(book), 0o755))
	require.NoError(t, os.WriteFile(book, []byte("book"), 0o644))
	video := filepath.Join(root, "Fresh Download", "Fresh Download S01E01.mkv")
	require.NoError(t, os.MkdirAll(filepath.Dir(video), 0o755))
	require.NoError(t, os.WriteFile(video, []byte("media"), 0o644))
	encoding, err := core.MarshalIndent([]string{root})
	require.NoError(t, err)
	require.NoError(t, os.WriteFile(filepath.Join(base, lan.MarkedFoldersFilename), encoding, 0o644))
	require.NoError(t, os.WriteFile(filepath.Join(base, core.MymediaConfigFilename),
		[]byte(`{"books_directory":`+strconv.Quote(root)+`}`), 0o644))
	storage.SaveItem(core.MediaItem{ID: "al:manga:105398", Type: core.MediaTypeManga, Title: "Example Anime"})

	response := do(t, handler, http.MethodGet, "/api/media/untracked", nil)
	requireStatus(t, response, http.StatusOK)
	require.Equal(t, []watchlistapi.UntrackedMediaEntry{
		{Path: filepath.Join(root, "Fresh Download"), Name: "Fresh Download", Root: root},
	}, decodeJSON[[]watchlistapi.UntrackedMediaEntry](t, response))
}

func writeHistorySnapshotForTest(t *testing.T, base, played string) {
	t.Helper()
	dir := history.GetHistoryDir(base)
	require.NoError(t, os.MkdirAll(dir, 0o755))
	data, err := core.MarshalIndent(history.LocalWatchHistorySnapshot{
		Hostname: "peer", Shows: []history.LocalShowWatchHistory{
			{ID: "tt1234568", LastWatchedPath: played, LastWatchedAt: time.Now().UTC(), Reported: true},
		},
	})
	require.NoError(t, err)
	require.NoError(t, os.WriteFile(filepath.Join(dir, "peer.json"), data, 0o644))
	storage.RefreshEventStoreFromDisk()
}
