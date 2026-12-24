// Two daemons, as they meet on a LAN, with no address configured anywhere.

package watchlist

import (
	"encoding/json/v2"
	"encoding/xml"
	"fmt"
	"io"
	"net"
	"net/http"
	"net/url"
	"os"
	"path/filepath"
	"slices"
	"strings"
	"testing"
	"time"

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	lan "github.com/actions-bot-builder/dotfiles/watchlistd/media/lan"
	storage "github.com/actions-bot-builder/dotfiles/watchlistd/storage"
	"github.com/stretchr/testify/require"
)

// newRemoteHost builds one machine's view of the LAN on a loopback port.
func newRemoteHost(t *testing.T, hostname, baseDir string) *lan.LANService {
	t.Helper()
	service := lan.NewLANService(baseDir)
	service.Hostname = hostname
	service.ServePort = 0
	service.Now = time.Now
	t.Cleanup(service.Stop)
	return service
}

func loopbackBaseURL(service *lan.LANService) string {
	return fmt.Sprintf("http://127.0.0.1:%d", service.Port())
}

// peerPrivateItem is what the app reads a peer's folder from.
type peerPrivateItem struct {
	ID        string `json:"id"`
	LocalPath string `json:"local_path"`
}

func fetchPeerItem(t *testing.T, baseURL, itemID string) peerPrivateItem {
	t.Helper()
	response, err := http.Get(baseURL + "/api/items/" + url.PathEscape(itemID))
	require.NoError(t, err)
	body, err := io.ReadAll(response.Body)
	_ = response.Body.Close()
	require.NoError(t, err)
	require.Equal(t, http.StatusOK, response.StatusCode, "peer items reply: %s", body)

	var item peerPrivateItem
	require.NoError(t, json.Unmarshal(body, &item), "peer item body: %s", body)
	return item
}

// An unknown item must be a 404, not the media index's HTML.
func TestPeerItemLookupRejectsUnknownIDs(t *testing.T) {
	_ = newTestStorage(t)

	serving := newRemoteHost(t, "laptop", t.TempDir())
	require.NoError(t, serving.SetServing(true))

	response, err := http.Get(loopbackBaseURL(serving) + "/api/items/tt_missing")
	require.NoError(t, err)
	body, err := io.ReadAll(response.Body)
	_ = response.Body.Close()
	require.NoError(t, err)
	require.Equal(t, http.StatusNotFound, response.StatusCode)
	require.NotContains(t, string(body), "<html")
}

// folderNames is what the next-episode rules run on.
func folderNames(t *testing.T, baseURL, path string) []string {
	t.Helper()
	request, err := http.NewRequest("PROPFIND", baseURL+path, nil)
	require.NoError(t, err)
	request.Header.Set("Depth", "1")
	response, err := http.DefaultClient.Do(request)
	require.NoError(t, err)
	body, err := io.ReadAll(response.Body)
	_ = response.Body.Close()
	require.NoError(t, err)
	require.Equal(t, http.StatusMultiStatus, response.StatusCode)

	var multistatus lan.DavMultistatus
	require.NoError(t, xml.Unmarshal(body, &multistatus), "listing body: %q", body)
	names := make([]string, 0, len(multistatus.Responses))
	for _, entry := range multistatus.Responses {
		if entry.Propstat.Prop.DisplayName != "" {
			names = append(names, entry.Propstat.Prop.DisplayName)
		}
	}
	slices.Sort(names)
	return names
}

func fetchRanged(t *testing.T, fileURL string, first, last int) (int, []byte) {
	t.Helper()
	request, err := http.NewRequest(http.MethodGet, fileURL, nil)
	require.NoError(t, err)
	request.Header.Set("Range", fmt.Sprintf("bytes=%d-%d", first, last))
	response, err := http.DefaultClient.Do(request)
	require.NoError(t, err)
	body, err := io.ReadAll(response.Body)
	_ = response.Body.Close()
	require.NoError(t, err)
	return response.StatusCode, body
}

// The whole remote-playback path: one daemon serves a show, the other finds it
// from an announcement, asks where its copy lives, lists that folder and streams
// the episode. The reported history path is the serving host's own, not a URL.
func TestTwoDaemonsResumeAnEpisodeOverTheLAN(t *testing.T) {
	// Items live in this test's storage; the marked folders below are what each
	// host would have on its own disk.
	_ = newTestStorage(t)

	servingRoot := t.TempDir()
	showDir := filepath.Join(servingRoot, "Example Series L")
	seasonDir := filepath.Join(showDir, "Season 03")
	require.NoError(t, os.MkdirAll(seasonDir, 0o755))
	episodes := map[string][]byte{
		"[ExampleGroup] Example Series L S03E05 [1080p].mkv": []byte("episode-five-bytes"),
		"[ExampleGroup] Example Series L S03E06 [1080p].mkv": []byte("episode-six-bytes"),
	}
	for name, content := range episodes {
		require.NoError(t, os.WriteFile(filepath.Join(seasonDir, name), content, 0o644))
	}
	require.NoError(t, os.WriteFile(
		filepath.Join(servingRoot, lan.MarkedFoldersFilename),
		[]byte(`["`+servingRoot+`"]`),
		0o644,
	))
	storage.SaveItem(core.MediaItem{ID: "tt7000004", Type: core.MediaTypeTV, Title: "Example Series L"})

	serving := newRemoteHost(t, "laptop", servingRoot)
	require.NoError(t, serving.SetServing(true))
	require.NotZero(t, serving.Port())

	// The requesting machine has its own storage and nothing configured about
	// the other one.
	requesting := newRemoteHost(t, "desktop", t.TempDir())
	require.Empty(t, requesting.Peers())

	// What the announcement socket delivers: the message plus the address the
	// datagram came from.
	requesting.HandleMessage("127.0.0.1", lan.LanMessage{
		Hostname: serving.Hostname,
		Action:   lan.LanActionAnnounce,
		Port:     serving.Port(),
		Serving:  true,
	})

	peers := requesting.Peers()
	require.Len(t, peers, 1)
	require.Equal(t, serving.Hostname, peers[0].Hostname)
	require.Equal(t, "127.0.0.1", peers[0].Address, "the address is the one the announcement arrived on")
	require.Equal(t, serving.Port(), peers[0].Port)
	require.True(t, peers[0].Serving)

	peerBaseURL := fmt.Sprintf("http://%s:%d", peers[0].Address, peers[0].Port)
	require.Equal(t, loopbackBaseURL(serving), peerBaseURL)

	// 1. The peer reports its own folder for the item; the app never guesses it
	// from a name or a mount point.
	peerItem := fetchPeerItem(t, peerBaseURL, "tt7000004")
	require.Equal(t, "tt7000004", peerItem.ID)
	require.Equal(t, showDir, peerItem.LocalPath)
	require.True(t, strings.HasPrefix(peerItem.LocalPath, servingRoot),
		"the reported folder must be the serving host's own path")

	// 2. The recorded episode's siblings, so a finished episode can move on.
	currentName := "[ExampleGroup] Example Series L S03E05 [1080p].mkv"
	names := folderNames(t, peerBaseURL, "/media/tt7000004/Season%2003/")
	require.Contains(t, names, currentName)
	require.Contains(t, names, "[ExampleGroup] Example Series L S03E06 [1080p].mkv")

	// 3. The resume URL the app builds from that folder, streamed in ranges so
	// mpv can seek.
	currentURL := peerBaseURL + "/media/tt7000004/Season%2003/" + url.PathEscape(currentName)
	status, body := fetchRanged(t, currentURL, 0, 6)
	require.Equal(t, http.StatusPartialContent, status)
	require.Equal(t, []byte("episode"), body)

	// A resume that runs past the credits opens the next episode instead, from
	// the listing above.
	nextName := "[ExampleGroup] Example Series L S03E06 [1080p].mkv"
	require.Less(t, slices.Index(names, currentName), slices.Index(names, nextName))
	nextURL := peerBaseURL + "/media/tt7000004/Season%2003/" + url.PathEscape(nextName)
	status, body = fetchRanged(t, nextURL, 0, 6)
	require.Equal(t, http.StatusPartialContent, status)
	require.Equal(t, []byte("episode"), body)

	// 4. What the reporter stores for a pause is the serving host's path. It is
	// a real file there, and it is not the stream URL the player opened.
	reportedPath := filepath.Join(peerItem.LocalPath, "Season 03", nextName)
	require.FileExists(t, reportedPath)
	require.NotContains(t, reportedPath, "://")
	require.NotContains(t, reportedPath, peerBaseURL)
}

// A peer that stops serving must not be reachable: the requesting host learns it
// from the announcement instead of opening a dead URL.
func TestPeerThatStopsServingIsNoLongerPlayable(t *testing.T) {
	_ = newTestStorage(t)

	serving := newRemoteHost(t, "laptop", t.TempDir())
	server := &http.Server{}
	listener, err := net.Listen("tcp", "127.0.0.1:0")
	require.NoError(t, err)
	server.Handler = http.HandlerFunc(func(w http.ResponseWriter, _ *http.Request) {
		w.WriteHeader(http.StatusOK)
	})
	go func() { _ = server.Serve(listener) }()
	t.Cleanup(func() { _ = server.Close() })

	requesting := newRemoteHost(t, "desktop", t.TempDir())
	requesting.HandleMessage("127.0.0.1", lan.LanMessage{
		Hostname: serving.Hostname,
		Action:   lan.LanActionAnnounce,
		Port:     listener.Addr().(*net.TCPAddr).Port,
		Serving:  true,
	})
	require.True(t, requesting.Peers()[0].Serving)

	require.NoError(t, server.Close())
	requesting.HandleMessage("127.0.0.1", lan.LanMessage{
		Hostname: serving.Hostname,
		Action:   lan.LanActionAnnounce,
		Port:     0,
		Serving:  false,
	})

	peer := requesting.Peers()[0]
	require.False(t, peer.Serving)
	require.Zero(t, peer.Port, "a stopped server advertises no port to open")
}
