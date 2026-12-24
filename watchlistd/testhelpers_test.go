// Shared test scaffolding: sandboxed storage, event store, HTTP handler and response helpers.

package watchlist

import (
	"bytes"
	"context"
	"encoding/json/v2"
	"io"
	"net/http"
	"net/http/httptest"
	"path/filepath"
	"strings"
	"testing"
	"time"

	app "github.com/actions-bot-builder/dotfiles/watchlistd/app"
	catalogue "github.com/actions-bot-builder/dotfiles/watchlistd/catalogue"
	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	"github.com/actions-bot-builder/dotfiles/watchlistd/internal/config"
	history "github.com/actions-bot-builder/dotfiles/watchlistd/media/history"
	lan "github.com/actions-bot-builder/dotfiles/watchlistd/media/lan"
	storage "github.com/actions-bot-builder/dotfiles/watchlistd/storage"
	"github.com/stretchr/testify/require"
)

// resetWatchlistTestState drops the package-level state a previous test can
// leave behind. Tests share one process, so a store, a provider check stamp or
// a resolved local path left in place quietly changes what the next test reads;
// go test -shuffle=on turns any such leak into a failure.
func resetWatchlistTestState() {
	storage.SetStorageConfig(nil)
	core.SetEventStore(nil)
	core.SetMasterNode(false)
	core.ResetWatchlistBackgroundJobTracking()
	core.CheckCacheMu.Lock()
	core.CheckCache = make(map[string]time.Time)
	core.CheckCacheMu.Unlock()

	lan.LocalPathCacheMu.Lock()
	lan.LocalPathCache = map[string]lan.LocalPathIndexEntry{}
	lan.LocalPathCacheMu.Unlock()

	history.MpvLogTailState.Invalidate()
}

// useTestStorage points the package at a temp directory and hands it back at the
// end of the test, so no test runs against a directory another one created. The
// full reset runs on both sides: the next test starts from nothing even when the
// previous one did not use a helper.
func useTestStorage(t *testing.T, baseDir string) {
	t.Helper()
	resetWatchlistTestState()
	storage.SetStorageConfig(&core.StorageConfig{BaseDir: baseDir})
	t.Cleanup(resetWatchlistTestState)
}

func useTestStorageWithStore(t *testing.T, baseDir string, store core.WatchlistStore) {
	t.Helper()
	resetWatchlistTestState()
	storage.SetStorageConfig(&core.StorageConfig{BaseDir: baseDir, Store: store})
	t.Cleanup(resetWatchlistTestState)
}

func newTestStorage(t *testing.T) string {
	t.Helper()
	dir := t.TempDir()
	useTestStorage(t, dir)
	return dir
}

func newTestItemRatingsCache(t *testing.T) *catalogue.ItemRatingsCache {
	t.Helper()
	return catalogue.NewItemRatingsCacheAt(filepath.Join(t.TempDir(), catalogue.ItemRatingsFileName))
}

func ptr[T any](v T) *T { return &v }

// statusPtr keeps MediaItem fixtures on the mediaStatus* model values; the
// field itself stores the wire string.
func statusPtr(status core.MediaStatus) *string { return ptr(string(status)) }

type roundTripFunc func(req *http.Request) *http.Response

func (f roundTripFunc) RoundTrip(req *http.Request) (*http.Response, error) {
	return f(req), nil
}

// newTestRequest mirrors the generated client by labelling bodies as JSON.
func newTestRequest(method, target string, body io.Reader) *http.Request {
	request := httptest.NewRequest(method, target, body)
	if body != nil {
		request.Header.Set("Content-Type", "application/json")
	}
	return request
}

func setupTestApp(t *testing.T) (http.Handler, string, string) {
	t.Helper()
	t.Setenv("GH_TOKEN", "")
	t.Setenv("GITHUB_TOKEN", "")
	tmpDir := t.TempDir()
	repoPath := t.TempDir()

	useTestStorage(t, tmpDir)

	cfg := &config.Settings{}
	cfg.DotfilesWatcher.RepoPath = repoPath

	previousClient, previousWikidataClient := core.HttpClient, catalogue.WikidataHTTPClient
	stub := &http.Client{Transport: roundTripFunc(func(req *http.Request) *http.Response {
		status := http.StatusOK
		if strings.Contains(req.URL.Host, "tvmaze.com") {
			status = http.StatusNotFound
		}
		return jsonResponse(status, `{}`)
	})}
	core.HttpClient, catalogue.WikidataHTTPClient = stub, stub
	// Cleanups run last-registered-first: waiting for this test's background
	// jobs has to happen before the client is put back, or a late goroutine
	// reads httpClient while the next test writes it.
	t.Cleanup(func() { core.HttpClient, catalogue.WikidataHTTPClient = previousClient, previousWikidataClient })
	t.Cleanup(core.WaitForWatchlistBackgroundJobs)
	t.Cleanup(lan.WaitForLocalPathScans)

	return newValidatedWatchlistHandler(t, cfg), tmpDir, repoPath
}

func newValidatedWatchlistHandler(t *testing.T, cfg *config.Settings) http.Handler {
	t.Helper()
	handler, err := app.NewWatchlistHandler(context.Background(), cfg)
	require.NoError(t, err)
	return validateOpenAPIResponses(t, handler)
}

// stubHTTPClient points every metadata client the package shares at handler.
// Provider tests assert on the mapped result, so they need the transport, not a
// real endpoint.
func stubHTTPClient(t *testing.T, handler func(*http.Request) *http.Response) {
	t.Helper()
	previous, previousWikidata := core.HttpClient, catalogue.WikidataHTTPClient
	stub := &http.Client{Transport: roundTripFunc(handler)}
	core.HttpClient, catalogue.WikidataHTTPClient = stub, stub
	t.Cleanup(func() { core.HttpClient, catalogue.WikidataHTTPClient = previous, previousWikidata })
}

// jsonResponse is the one canned provider response the suite builds: a status
// and a body, whether the test supplies JSON, HTML or XML.
func jsonResponse(status int, body string) *http.Response {
	return &http.Response{
		StatusCode: status,
		Body:       io.NopCloser(strings.NewReader(body)),
		Header:     make(http.Header),
	}
}

func do(t *testing.T, handler http.Handler, method, target string, body io.Reader) *httptest.ResponseRecorder {
	t.Helper()
	recorder := httptest.NewRecorder()
	handler.ServeHTTP(recorder, newTestRequest(method, target, body))
	return recorder
}

func doJSON(t *testing.T, handler http.Handler, method, target string, payload any) *httptest.ResponseRecorder {
	t.Helper()
	if payload == nil {
		return do(t, handler, method, target, nil)
	}
	body, err := json.Marshal(payload)
	require.NoError(t, err)
	return do(t, handler, method, target, bytes.NewReader(body))
}

type patchRequest struct {
	OperationID           string `json:"operation_id"`
	core.PatchItemPayload `json:",inline"`
}

func patchRequestBody(operationID string, patch core.PatchItemPayload) patchRequest {
	return patchRequest{OperationID: operationID, PatchItemPayload: patch}
}

func decodeJSON[T any](t *testing.T, recorder *httptest.ResponseRecorder) T {
	t.Helper()
	var value T
	require.NoError(t, json.Unmarshal(recorder.Body.Bytes(), &value), recorder.Body.String())
	return value
}

func addItem(t *testing.T, handler http.Handler, payload core.CreateItemPayload) {
	t.Helper()
	recorder := doJSON(t, handler, http.MethodPost, "/api/items", payload)
	require.Equal(t, http.StatusCreated, recorder.Code, recorder.Body.String())
}

func requireStatus(t *testing.T, recorder *httptest.ResponseRecorder, status int) {
	t.Helper()
	require.Equal(t, status, recorder.Code, "%s %s", recorder.Body.String(), recorder.Header())
}

// setupEventStoreTest wires the package to a fresh JSONL event store. It also
// resets storage, so a caller that needs a specific base directory calls
// useTestStorageWithStore again afterwards — or uses useEventStoreStorage.
func setupEventStoreTest(t *testing.T) *storage.JSONLStore {
	t.Helper()
	disableCalendarGistForTest(t)
	root := t.TempDir()
	store, err := storage.NewJSONLStore(root, "node-a")
	require.NoError(t, err)
	useTestStorageWithStore(t, root, store)
	core.SetMasterNode(false)
	t.Cleanup(func() {
		core.WaitForWatchlistBackgroundJobs()
		storage.SetStorageConfig(nil)
		core.SetMasterNode(false)
	})
	return store
}

// useEventStoreStorage gives the test a temp base directory backed by a fresh
// event store, and returns that base directory.
func useEventStoreStorage(t *testing.T) string {
	t.Helper()
	baseDir := t.TempDir()
	useTestStorageWithStore(t, baseDir, setupEventStoreTest(t))
	return baseDir
}
