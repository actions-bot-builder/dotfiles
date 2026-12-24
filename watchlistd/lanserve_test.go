package watchlist

import (
	"context"
	"crypto/sha256"
	"encoding/json/v2"
	"fmt"
	"io"
	"net"
	"net/http"
	"net/http/httptest"
	"os"
	"path/filepath"
	"strconv"
	"strings"
	"sync"
	"testing"
	"time"

	app "github.com/actions-bot-builder/dotfiles/watchlistd/app"
	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	lanpkg "github.com/actions-bot-builder/dotfiles/watchlistd/media/lan"
	storage "github.com/actions-bot-builder/dotfiles/watchlistd/storage"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
	"github.com/actions-bot-builder/dotfiles/watchlistd/internal/config"
	"github.com/stretchr/testify/require"
)

func newTestLANService(t *testing.T, hostname string) *lanpkg.LANService {
	t.Helper()
	service := lanpkg.NewLANService(core.GetBaseDir())
	service.Hostname = hostname
	service.ServePort = 0
	service.Now = time.Now
	t.Cleanup(service.Stop)
	return service
}

func startTestLANService(t *testing.T) *lanpkg.LANService {
	t.Helper()
	service := newTestLANService(t, "laptop")
	require.NoError(t, service.SetServing(true))
	require.True(t, service.Serving())
	require.NotZero(t, service.Port())
	return service
}

func propfind(t *testing.T, baseURL, path string) (int, string) {
	t.Helper()
	request, err := http.NewRequest("PROPFIND", baseURL+path, nil)
	require.NoError(t, err)
	request.Header.Set("Depth", "1")
	response, err := http.DefaultClient.Do(request)
	require.NoError(t, err)
	defer func() { _ = response.Body.Close() }()
	body, err := io.ReadAll(response.Body)
	require.NoError(t, err)
	return response.StatusCode, string(body)
}

func TestLANServiceServesMediaOverWebDAV(t *testing.T) {
	baseDir := newTestStorage(t)
	mediaRoot := filepath.Join(baseDir, "media")
	showDir := filepath.Join(mediaRoot, "Example Series A", "Season 01")
	require.NoError(t, os.MkdirAll(showDir, 0o755))
	require.NoError(t, os.WriteFile(filepath.Join(showDir, "ep1.mkv"), []byte("0123456789"), 0o644))
	require.NoError(t, os.WriteFile(
		filepath.Join(baseDir, lanpkg.MarkedFoldersFilename),
		[]byte(`["`+mediaRoot+`"]`),
		0o644,
	))
	storage.SaveItem(core.MediaItem{ID: "tt7000001", Type: core.MediaTypeTV, Title: "Example Series A"})

	service := startTestLANService(t)
	baseURL := fmt.Sprintf("http://127.0.0.1:%d", service.Port())

	status, body := propfind(t, baseURL, "/media/")
	require.Equal(t, http.StatusMultiStatus, status)
	require.Contains(t, body, "multistatus")
	require.Contains(t, body, "tt7000001")
	require.Contains(t, body, "Example Series A")

	status, body = propfind(t, baseURL, "/media/tt7000001/")
	require.Equal(t, http.StatusMultiStatus, status)
	require.Contains(t, body, "Season 01")
	require.Contains(t, body, "<collection")

	fileURL := baseURL + "/media/tt7000001/Season%2001/ep1.mkv"
	response, err := http.Get(fileURL)
	require.NoError(t, err)
	data, err := io.ReadAll(response.Body)
	_ = response.Body.Close()
	require.NoError(t, err)
	require.Equal(t, http.StatusOK, response.StatusCode)
	require.Equal(t, "0123456789", string(data))

	// Range requests keep media streaming cheap for the remote player.
	request, err := http.NewRequest(http.MethodGet, fileURL, nil)
	require.NoError(t, err)
	request.Header.Set("Range", "bytes=2-5")
	response, err = http.DefaultClient.Do(request)
	require.NoError(t, err)
	data, err = io.ReadAll(response.Body)
	_ = response.Body.Close()
	require.NoError(t, err)
	require.Equal(t, http.StatusPartialContent, response.StatusCode)
	require.Equal(t, "2345", string(data))
}

// File names come from release names, which are not trusted input, and the
// listing is rendered for other devices: a quote in a name must not close the
// href attribute and turn the entry into markup.
func TestLANServiceListingEscapesHostileFileNames(t *testing.T) {
	baseDir := newTestStorage(t)
	mediaRoot := filepath.Join(baseDir, "media")
	seasonDir := filepath.Join(mediaRoot, "Example Series A", "Season 01")
	require.NoError(t, os.MkdirAll(seasonDir, 0o755))
	hostile := `ep1"onmouseover="alert(1).mkv`
	require.NoError(t, os.WriteFile(filepath.Join(seasonDir, hostile), []byte("data"), 0o644))
	require.NoError(t, os.WriteFile(
		filepath.Join(baseDir, lanpkg.MarkedFoldersFilename),
		[]byte(`["`+mediaRoot+`"]`),
		0o644,
	))
	storage.SaveItem(core.MediaItem{ID: "tt7000001", Type: core.MediaTypeTV, Title: "Example Series A"})

	service := startTestLANService(t)
	response, err := http.Get(fmt.Sprintf("http://127.0.0.1:%d/media/tt7000001/Season%%2001/", service.Port()))
	require.NoError(t, err)
	body, err := io.ReadAll(response.Body)
	_ = response.Body.Close()
	require.NoError(t, err)
	require.Equal(t, http.StatusOK, response.StatusCode)
	require.NotContains(t, string(body), `"onmouseover`)
	require.Contains(t, string(body), `%22onmouseover`)

	// The encoded link still resolves to the file on disk.
	status, _ := propfind(t, fmt.Sprintf("http://127.0.0.1:%d", service.Port()), "/media/tt7000001/Season%2001/")
	require.Equal(t, http.StatusMultiStatus, status)
}

// A remote player seeks with byte ranges, so a multi-megabyte file has to come
// back byte for byte from both ends; /api/status and /api/items are the same
// server's discovery endpoints.
func TestLANServiceStreamsLargeMediaFilesWithRanges(t *testing.T) {
	baseDir := newTestStorage(t)
	mediaRoot := filepath.Join(baseDir, "media")
	showDir := filepath.Join(mediaRoot, "Example Series A")
	require.NoError(t, os.MkdirAll(showDir, 0o755))

	const size = 5 << 20
	content := make([]byte, size)
	for i := range content {
		content[i] = byte(i % 251)
	}
	require.NoError(t, os.WriteFile(filepath.Join(showDir, "ep1.mkv"), content, 0o644))
	require.NoError(t, os.WriteFile(
		filepath.Join(baseDir, lanpkg.MarkedFoldersFilename),
		[]byte(`["`+mediaRoot+`"]`),
		0o644,
	))
	storage.SaveItem(core.MediaItem{ID: "tt7000001", Type: core.MediaTypeTV, Title: "Example Series A"})

	service := startTestLANService(t)
	baseURL := fmt.Sprintf("http://127.0.0.1:%d", service.Port())
	fileURL := baseURL + "/media/tt7000001/ep1.mkv"

	streamRequest, err := http.NewRequestWithContext(context.Background(), http.MethodGet, fileURL, nil)
	require.NoError(t, err)
	response, err := http.DefaultClient.Do(streamRequest)
	require.NoError(t, err)
	body, err := io.ReadAll(response.Body)
	_ = response.Body.Close()
	require.NoError(t, err)
	require.Equal(t, http.StatusOK, response.StatusCode)
	require.Equal(t, strconv.Itoa(size), response.Header.Get("Content-Length"))
	require.Equal(t, sha256.Sum256(content), sha256.Sum256(body),
		"the full stream must be byte-identical")

	request, err := http.NewRequestWithContext(context.Background(), http.MethodGet, fileURL, nil)
	require.NoError(t, err)
	request.Header.Set("Range", "bytes=1048576-2097151")
	response, err = http.DefaultClient.Do(request)
	require.NoError(t, err)
	ranged, err := io.ReadAll(response.Body)
	_ = response.Body.Close()
	require.NoError(t, err)
	require.Equal(t, http.StatusPartialContent, response.StatusCode)
	require.Equal(t, fmt.Sprintf("bytes 1048576-2097151/%d", size), response.Header.Get("Content-Range"))
	require.Equal(t, content[1<<20:2<<20], ranged, "a seek must return exactly the requested bytes")

	headRequest, err := http.NewRequestWithContext(context.Background(), http.MethodHead, fileURL, nil)
	require.NoError(t, err)
	response, err = http.DefaultClient.Do(headRequest)
	require.NoError(t, err)
	_ = response.Body.Close()
	require.Equal(t, http.StatusOK, response.StatusCode)
	require.Equal(t, strconv.Itoa(size), response.Header.Get("Content-Length"),
		"HEAD must describe the file the player is about to stream")

	statusRequest, err := http.NewRequestWithContext(context.Background(), http.MethodGet, baseURL+"/api/status", nil)
	require.NoError(t, err)
	response, err = http.DefaultClient.Do(statusRequest)
	require.NoError(t, err)
	status, err := io.ReadAll(response.Body)
	_ = response.Body.Close()
	require.NoError(t, err)
	require.Equal(t, http.StatusOK, response.StatusCode)
	require.Contains(t, string(status), `"hostname":"laptop"`)
	require.Contains(t, string(status), `"item_count":1`)

	itemsRequest, err := http.NewRequestWithContext(context.Background(), http.MethodGet, baseURL+"/api/items", nil)
	require.NoError(t, err)
	response, err = http.DefaultClient.Do(itemsRequest)
	require.NoError(t, err)
	items, err := io.ReadAll(response.Body)
	_ = response.Body.Close()
	require.NoError(t, err)
	require.Equal(t, http.StatusOK, response.StatusCode)
	require.Contains(t, string(items), `"id":"tt7000001"`)
	require.Contains(t, string(items), showDir)
}

func TestLANServiceServesBookFilesAsVirtualCollections(t *testing.T) {
	baseDir := newTestStorage(t)
	booksDir := filepath.Join(baseDir, "Books")
	require.NoError(t, os.MkdirAll(booksDir, 0o755))
	require.NoError(t, os.WriteFile(
		filepath.Join(booksDir, "Example Author A - Example Novel C.epub"),
		[]byte("epub-bytes"),
		0o644,
	))
	t.Setenv("MYMEDIA_BOOKS_DIR", booksDir)
	storage.SaveItem(core.MediaItem{ID: "ol:example-novel", Type: core.MediaTypeBook, Title: "Example Novel C"})

	service := startTestLANService(t)
	baseURL := fmt.Sprintf("http://127.0.0.1:%d", service.Port())

	status, body := propfind(t, baseURL, "/media/ol:example-novel/")
	require.Equal(t, http.StatusMultiStatus, status)
	require.Contains(t, body, "Example Author A - Example Novel C.epub")

	request, err := http.NewRequestWithContext(t.Context(), http.MethodGet,
		baseURL+"/media/ol:example-novel/Example%20Author%20A%20-%20Example%20Novel%20C.epub", nil)
	require.NoError(t, err)
	response, err := http.DefaultClient.Do(request)
	require.NoError(t, err)
	data, err := io.ReadAll(response.Body)
	_ = response.Body.Close()
	require.NoError(t, err)
	require.Equal(t, "epub-bytes", string(data))
}

func TestLANServiceRejectsPathTraversalAndUnknownItems(t *testing.T) {
	baseDir := newTestStorage(t)
	mediaRoot := filepath.Join(baseDir, "media")
	showDir := filepath.Join(mediaRoot, "Example Series A")
	require.NoError(t, os.MkdirAll(showDir, 0o755))
	require.NoError(t, os.WriteFile(filepath.Join(showDir, "ep1.mkv"), []byte("x"), 0o644))
	require.NoError(t, os.WriteFile(
		filepath.Join(baseDir, lanpkg.MarkedFoldersFilename),
		[]byte(`["`+mediaRoot+`"]`),
		0o644,
	))
	storage.SaveItem(core.MediaItem{ID: "tt7000001", Type: core.MediaTypeTV, Title: "Example Series A"})

	service := startTestLANService(t)
	require.False(t, service.PathAllowed(filepath.Join(baseDir, lanpkg.MarkedFoldersFilename)))

	for _, escaped := range []string{
		"../../etc/passwd",
		"Season/../../../etc/passwd",
		"/etc/passwd",
	} {
		resolved, ok := service.ResolveMediaTarget("tt7000001", escaped)
		if ok {
			require.NotContains(t, resolved.AbsPath, "..")
			require.Truef(t, strings.HasPrefix(resolved.AbsPath, mediaRoot),
				"path escaped the media root: %q -> %q", escaped, resolved.AbsPath)
		}
	}
	require.False(t, service.PathAllowed("/etc/passwd"))

	_, ok := service.ResolveMediaTarget("missing-item", "")
	require.False(t, ok)
}

// A symlink planted inside a shared folder must not hand the LAN a file from
// outside the marked roots: pathAllowed's textual check cannot see it, but the
// Stat that classifies the target and http.ServeFile both follow it.
func TestLANServiceRejectsSymlinksLeavingTheMediaRoots(t *testing.T) {
	baseDir := newTestStorage(t)
	mediaRoot := filepath.Join(baseDir, "media")
	showDir := filepath.Join(mediaRoot, "Example Series A")
	require.NoError(t, os.MkdirAll(showDir, 0o755))
	require.NoError(t, os.WriteFile(filepath.Join(showDir, "ep1.mkv"), []byte("inside"), 0o644))

	secret := filepath.Join(baseDir, "secret.txt")
	require.NoError(t, os.WriteFile(secret, []byte("outside the media roots"), 0o600))
	require.NoError(t, os.Symlink(secret, filepath.Join(showDir, "leak.mkv")))
	require.NoError(t, os.Symlink(
		filepath.Join(showDir, "ep1.mkv"),
		filepath.Join(showDir, "alias.mkv"),
	))
	require.NoError(t, os.WriteFile(
		filepath.Join(baseDir, lanpkg.MarkedFoldersFilename),
		[]byte(`["`+mediaRoot+`"]`),
		0o644,
	))
	storage.SaveItem(core.MediaItem{ID: "tt7000001", Type: core.MediaTypeTV, Title: "Example Series A"})

	service := startTestLANService(t)
	baseURL := fmt.Sprintf("http://127.0.0.1:%d", service.Port())

	_, ok := service.ResolveMediaTarget("tt7000001", "leak.mkv")
	require.False(t, ok, "a symlink out of the media root must not resolve")
	response, err := http.Get(baseURL + "/media/tt7000001/leak.mkv")
	require.NoError(t, err)
	_ = response.Body.Close()
	require.Equal(t, http.StatusNotFound, response.StatusCode)

	// A link whose target stays inside the roots still serves: media libraries
	// use symlinks legitimately.
	response, err = http.Get(baseURL + "/media/tt7000001/alias.mkv")
	require.NoError(t, err)
	data, err := io.ReadAll(response.Body)
	_ = response.Body.Close()
	require.NoError(t, err)
	require.Equal(t, http.StatusOK, response.StatusCode)
	require.Equal(t, "inside", string(data))
}

func TestLANServicePeerStartAndStopRequests(t *testing.T) {
	_ = newTestStorage(t)

	service := newTestLANService(t, "desktop")
	require.False(t, service.Serving())

	// The peer's announcement owns its serving state.
	service.HandleMessage("192.0.2.42", lanpkg.LanMessage{
		Hostname: "laptop",
		Action:   lanpkg.LanActionAnnounce,
		Port:     18086,
		Serving:  true,
	})
	require.False(t, service.Serving())
	peers := service.Peers()
	require.Len(t, peers, 1)
	require.Equal(t, "laptop", peers[0].Hostname)
	require.Equal(t, "192.0.2.42", peers[0].Address)
	require.Equal(t, 18086, peers[0].Port)
	require.True(t, peers[0].Serving)

	service.HandleMessage("192.0.2.42", lanpkg.LanMessage{
		Hostname: "laptop",
		Action:   lanpkg.LanActionStart,
	})
	require.True(t, service.Serving(), "a start request must start the local server")
	require.Equal(t, 18086, service.Peers()[0].Port,
		"a start request must not clobber the peer's announced state")
	require.True(t, service.Peers()[0].Serving)

	// Announcements from this host are ignored so a loopback broadcast does
	// not register the node as its own peer.
	service.HandleMessage("192.0.2.42", lanpkg.LanMessage{
		Hostname: "desktop",
		Action:   lanpkg.LanActionAnnounce,
		Serving:  true,
	})
	require.Len(t, service.Peers(), 1)

	service.HandleMessage("192.0.2.42", lanpkg.LanMessage{
		Hostname: "laptop",
		Action:   lanpkg.LanActionStop,
	})
	require.False(t, service.Serving(), "a stop request must stop the local server")

	service.HandleMessage("192.0.2.42", lanpkg.LanMessage{
		Hostname: "laptop",
		Action:   lanpkg.LanActionAnnounce,
		Port:     0,
		Serving:  false,
	})
	require.False(t, service.Peers()[0].Serving)
}

// A peer that goes quiet must disappear from the list: a stale serving entry
// makes the app open a WebDAV URL for a machine that no longer answers.
func TestLANPeersExpireWithoutFreshAnnouncements(t *testing.T) {
	_ = newTestStorage(t)

	service := newTestLANService(t, "desktop")
	now := time.Now()
	service.Now = func() time.Time { return now }

	service.HandleMessage("192.0.2.42", lanpkg.LanMessage{
		Hostname: "laptop",
		Action:   lanpkg.LanActionAnnounce,
		Port:     18086,
		Serving:  true,
	})
	require.Len(t, service.Peers(), 1)

	// Polling just inside the TTL still reports the peer.
	now = now.Add(lanpkg.LanPeerTTL - time.Second)
	require.Len(t, service.Peers(), 1)

	// No announcement arrived, so the entry expires and stops being advertised.
	now = now.Add(2 * time.Second)
	require.Empty(t, service.Peers())
}

func TestLANControlRoutesRequestPeerServing(t *testing.T) {
	_ = newTestStorage(t)

	service := newTestLANService(t, "desktop")
	messages := make(chan lanpkg.LanMessage, 8)
	service.BroadcastFn = func(msg lanpkg.LanMessage) { messages <- msg }
	server := app.NewWatchlistServer(context.Background(), &config.Settings{}, newTestItemRatingsCache(t))
	server.Lan = service
	mux := http.NewServeMux()
	watchlistapi.HandlerFromMux(watchlistapi.NewStrictHandler(server, nil), mux)

	waitForAction := func(action lanpkg.LanAction) lanpkg.LanMessage {
		t.Helper()
		deadline := time.After(2 * time.Second)
		for {
			select {
			case msg := <-messages:
				if msg.Action == action {
					return msg
				}
			case <-deadline:
				t.Fatalf("no %s command broadcast", action)
			}
		}
	}

	post := func(payload string) *httptest.ResponseRecorder {
		t.Helper()
		recorder := httptest.NewRecorder()
		request := httptest.NewRequest(http.MethodPost, "/api/lan/serving", strings.NewReader(payload))
		mux.ServeHTTP(recorder, request)
		return recorder
	}

	recorder := post(`{"enabled":true}`)
	require.Equal(t, http.StatusOK, recorder.Code)
	require.False(t, service.Serving(),
		"the toggle must only ask peers, not start the local server")
	startMsg := waitForAction(lanpkg.LanActionStart)
	require.True(t, startMsg.Serving)
	require.Equal(t, "desktop", startMsg.Hostname)
	var status lanpkg.LANStatus
	require.NoError(t, json.Unmarshal(recorder.Body.Bytes(), &status))
	require.False(t, status.Serving)
	require.Equal(t, "desktop", status.Hostname)

	// A peer may have asked this host to serve; switching the shared toggle off
	// must release the local server too.
	require.NoError(t, service.SetServing(true))
	require.True(t, service.Serving())
	recorder = post(`{"enabled":false}`)
	require.Equal(t, http.StatusOK, recorder.Code)
	require.False(t, service.Serving())
	stopMsg := waitForAction(lanpkg.LanActionStop)
	require.False(t, stopMsg.Serving)

	recorder = post(`not-json`)
	require.Equal(t, http.StatusBadRequest, recorder.Code)

	recorder = httptest.NewRecorder()
	mux.ServeHTTP(recorder, httptest.NewRequest(http.MethodGet, "/api/lan/peers", nil))
	require.Equal(t, http.StatusOK, recorder.Code)

	recorder = httptest.NewRecorder()
	mux.ServeHTTP(recorder, httptest.NewRequest(http.MethodGet, "/api/lan/status", nil))
	require.Equal(t, http.StatusOK, recorder.Code)
	require.Contains(t, recorder.Body.String(), `"serving":false`)
}

// The switch is a single on/off control, so a request that is superseded before
// its UDP retries have gone out must not keep retrying: a retried start landing
// after the stop that followed it would leave peers serving with the switch off.
func TestLANPeerRequestsDoNotResendSupersededCommands(t *testing.T) {
	_ = newTestStorage(t)

	service := newTestLANService(t, "desktop")
	var mu sync.Mutex
	var actions []lanpkg.LanAction
	service.BroadcastFn = func(msg lanpkg.LanMessage) {
		mu.Lock()
		actions = append(actions, msg.Action)
		mu.Unlock()
	}
	start := lanpkg.LanMessage{Hostname: "desktop", Action: lanpkg.LanActionStart, Serving: true}
	stop := lanpkg.LanMessage{Hostname: "desktop", Action: lanpkg.LanActionStop}

	// A stop went out while the start was still between its retries.
	service.ReqSeq = 2
	service.ResendRequest(1, start, 0)
	require.Empty(t, actions, "the superseded start must not follow the stop")

	// The newest request keeps retrying, so one lost datagram is not fatal.
	service.ResendRequest(2, stop, 0)
	require.Equal(t, []lanpkg.LanAction{lanpkg.LanActionStop, lanpkg.LanActionStop}, actions)
}

// A peer asking this host to serve must still get a server when another app
// already holds the configured port: announcements carry the bound port, so an
// ephemeral one reaches the peers instead of leaving them unserved.
func TestLANServiceServesOnEphemeralPortWhenPreferredPortIsTaken(t *testing.T) {
	blocker, err := net.Listen("tcp", "0.0.0.0:0")
	require.NoError(t, err)
	t.Cleanup(func() { _ = blocker.Close() })

	service := newTestLANService(t, "desktop")
	service.ServePort = blocker.Addr().(*net.TCPAddr).Port
	require.NoError(t, service.SetServing(true))

	require.True(t, service.Serving())
	require.NotZero(t, service.Port())
	require.NotEqual(t, service.ServePort, service.Port(),
		"the busy preferred port must not leave the peer unserved")
}

func TestLANServiceInventoryIsSortedAndCached(t *testing.T) {
	baseDir := newTestStorage(t)
	mediaRoot := filepath.Join(baseDir, "media")
	for _, title := range []string{"Example Series A", "Example Series B"} {
		dir := filepath.Join(mediaRoot, title)
		require.NoError(t, os.MkdirAll(dir, 0o755))
		require.NoError(t, os.WriteFile(filepath.Join(dir, "ep1.mkv"), []byte("x"), 0o644))
	}
	require.NoError(t, os.WriteFile(
		filepath.Join(baseDir, lanpkg.MarkedFoldersFilename),
		[]byte(`["`+mediaRoot+`"]`),
		0o644,
	))
	storage.SaveItem(core.MediaItem{ID: "tt2", Type: core.MediaTypeTV, Title: "Example Series A"})
	storage.SaveItem(core.MediaItem{ID: "tt1", Type: core.MediaTypeTV, Title: "Example Series B"})

	service := newTestLANService(t, "laptop")
	items := service.Inventory()
	require.Len(t, items, 2)
	require.Equal(t, "tt1", items[0].ID)
	require.Equal(t, "tt2", items[1].ID)
	require.Equal(t, filepath.Join(mediaRoot, "Example Series B"), items[0].LocalPath)
}

func TestLANServiceInventoryRefreshesExpiredSnapshot(t *testing.T) {
	baseDir := newTestStorage(t)
	mediaRoot := filepath.Join(baseDir, "media")
	firstDir := filepath.Join(mediaRoot, "First Show")
	require.NoError(t, os.MkdirAll(firstDir, 0755))
	require.NoError(t, os.WriteFile(filepath.Join(firstDir, "ep1.mkv"), []byte("x"), 0644))
	require.NoError(t, os.WriteFile(
		filepath.Join(baseDir, lanpkg.MarkedFoldersFilename),
		[]byte(`["`+mediaRoot+`"]`),
		0644,
	))
	storage.SaveItem(core.MediaItem{ID: "tt1", Type: core.MediaTypeTV, Title: "First Show"})

	service := newTestLANService(t, "laptop")
	now := time.Date(2026, time.November, 22, 12, 0, 0, 0, time.UTC)
	service.Now = func() time.Time { return now }
	require.Len(t, service.Inventory(), 1)

	secondDir := filepath.Join(mediaRoot, "Second Show")
	require.NoError(t, os.MkdirAll(secondDir, 0755))
	require.NoError(t, os.WriteFile(filepath.Join(secondDir, "ep1.mkv"), []byte("x"), 0644))
	storage.SaveItem(core.MediaItem{ID: "tt2", Type: core.MediaTypeTV, Title: "Second Show"})
	require.Len(t, service.Inventory(), 1, "the valid snapshot remains cached until its TTL expires")

	now = now.Add(lanpkg.LanInventoryTTL)
	items := service.Inventory()
	require.Len(t, items, 2)
	require.Equal(t, "tt1", items[0].ID)
	require.Equal(t, "tt2", items[1].ID)
}
