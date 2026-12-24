package watchlist

import (
	"encoding/json"
	"net/http"
	"os"
	"path/filepath"
	"strings"
	"testing"

	app "github.com/actions-bot-builder/dotfiles/watchlistd/app"
	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	storage "github.com/actions-bot-builder/dotfiles/watchlistd/storage"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
	"github.com/samber/lo"
	"github.com/stretchr/testify/require"
)

// Machine-local fields survive a restart and come back on the listed item; the
// Qt client no longer keeps them.
func TestPatchItemStoresMachineLocalFields(t *testing.T) {
	handler, storageDir, _ := setupTestApp(t)
	created := do(t, handler, http.MethodPost, "/api/items", strings.NewReader(
		`{"id":"tt9100001","type":"book","title":"Example Novel C","total_units":412}`))
	require.Equal(t, http.StatusCreated, created.Code)

	patched := do(t, handler, http.MethodPatch, "/api/items/tt9100001", strings.NewReader(
		`{"operation_id":"local-fields-create","collection":"Sci-fi","last_read":"2020-11-01","poster_status":"review",`+
			`"kindle_ignored":true}`))
	require.Equal(t, http.StatusOK, patched.Code)

	stored, err := os.ReadFile(filepath.Join(storageDir, storage.LocalStateFilename))
	require.NoError(t, err, "machine-local state must be persisted beside the watchlist")
	var state storage.LocalState
	require.NoError(t, json.Unmarshal(stored, &state))
	require.Equal(t, "Sci-fi", state.Items["tt9100001"].Collection)
	require.Equal(t, "review", state.Items["tt9100001"].Poster)
	require.Equal(t, []string{"tt9100001"}, state.IgnoredKindleBooks)

	listed := do(t, handler, http.MethodGet, "/api/items", nil)
	require.Equal(t, http.StatusOK, listed.Code)
	var items []watchlistapi.MediaItem
	require.NoError(t, json.Unmarshal(listed.Body.Bytes(), &items))
	require.Len(t, items, 1)
	require.Equal(t, "Sci-fi", lo.FromPtr(items[0].Collection))
	require.Equal(t, "2020-11-01", lo.FromPtr(items[0].LastRead))
	require.Equal(t, "review", lo.FromPtr(items[0].PosterStatus))
	require.True(t, lo.FromPtr(items[0].KindleIgnored))

	// An empty string clears a field; omitting one leaves it alone.
	cleared := do(t, handler, http.MethodPatch, "/api/items/tt9100001", strings.NewReader(
		`{"operation_id":"local-fields-clear","collection":"","poster_status":"none"}`))
	require.Equal(t, http.StatusOK, cleared.Code)
	// A fresh target: unmarshalling into the previous maps would merge into them
	// and keep the keys this patch cleared.
	listed = do(t, handler, http.MethodGet, "/api/items", nil)
	var afterClear []map[string]json.RawMessage
	require.NoError(t, json.Unmarshal(listed.Body.Bytes(), &afterClear))
	require.NotContains(t, afterClear[0], core.MediaItemJSONStructFields.Key("Collection"))
	require.NotContains(t, afterClear[0], core.MediaItemJSONStructFields.Key("PosterStatus"))
	require.Contains(t, afterClear[0], core.MediaItemJSONStructFields.Key("LastRead"))
	require.Equal(t, `"2020-11-01"`, string(afterClear[0][core.MediaItemJSONStructFields.Key("LastRead")]))
}

// A Kindle import has the date before the item exists; a patch would 404.
func TestCreateItemStoresTheReadingDateFromThePayload(t *testing.T) {
	handler, storageDir, _ := setupTestApp(t)
	created := do(t, handler, http.MethodPost, "/api/items", strings.NewReader(
		`{"id":"tt9100002","type":"book","title":"Example Novel D","last_read":"2020-10-03"}`))
	require.Equal(t, http.StatusCreated, created.Code)

	stored, err := os.ReadFile(filepath.Join(storageDir, storage.LocalStateFilename))
	require.NoError(t, err)
	var state storage.LocalState
	require.NoError(t, json.Unmarshal(stored, &state))
	require.Equal(t, "2020-10-03", state.Items["tt9100002"].LastRead)

	listed := do(t, handler, http.MethodGet, "/api/items/tt9100002", nil)
	require.Equal(t, http.StatusOK, listed.Code)
	require.Contains(t, listed.Body.String(), `"last_read":"2020-10-03"`)
}

// A hand-edited file with a typo used to answer every later edit with the same
// 500 and no way back: the save refused to replace what it could not read.
func TestUnreadableLocalStateIsQuarantinedInsteadOfBlockingEdits(t *testing.T) {
	handler, storageDir, _ := setupTestApp(t)
	created := do(t, handler, http.MethodPost, "/api/items", strings.NewReader(
		`{"id":"tt9100003","type":"book","title":"Example Novel C"}`))
	require.Equal(t, http.StatusCreated, created.Code)

	unreadable := []byte("{\"revision\":1,\"items\":{\"tt9100003\":{\"collection\":")
	require.NoError(t, os.WriteFile(filepath.Join(storageDir, storage.LocalStateFilename), unreadable, 0o644))

	patched := do(t, handler, http.MethodPatch, "/api/items/tt9100003", strings.NewReader(
		`{"operation_id":"local-after-corruption","collection":"Repaired shelf"}`))
	require.Equal(t, http.StatusOK, patched.Code, patched.Body.String())

	listed := do(t, handler, http.MethodGet, "/api/items/tt9100003", nil)
	require.Equal(t, http.StatusOK, listed.Code)
	require.Contains(t, listed.Body.String(), `"collection":"Repaired shelf"`)

	recovered, err := os.ReadDir(filepath.Join(storageDir, storage.LocalStateRecoveryDirName))
	require.NoError(t, err, "the unreadable bytes must be kept for a human")
	require.Len(t, recovered, 1)
	preserved, err := os.ReadFile(filepath.Join(storageDir, storage.LocalStateRecoveryDirName, recovered[0].Name()))
	require.NoError(t, err)
	require.Equal(t, unreadable, preserved)

	stored, err := os.ReadFile(filepath.Join(storageDir, storage.LocalStateFilename))
	require.NoError(t, err)
	var state storage.LocalState
	require.NoError(t, json.Unmarshal(stored, &state))
	require.Equal(t, "Repaired shelf", state.Items["tt9100003"].Collection)
}

// The next mutation rolls a pending intent forward; one that cannot be decoded
// used to fail every request from then on.
func TestUnreadablePatchIntentIsQuarantinedAndTheEditGoesThrough(t *testing.T) {
	handler, storageDir, _ := setupTestApp(t)
	created := do(t, handler, http.MethodPost, "/api/items", strings.NewReader(
		`{"id":"tt9100004","type":"book","title":"Children of Example Novel C"}`))
	require.Equal(t, http.StatusCreated, created.Code)

	unreadable := []byte(`{"operation_id":"unfinished","fingerprint":`)
	require.NoError(t, os.WriteFile(filepath.Join(storageDir, storage.PatchWALFilename), unreadable, 0o600))

	patched := do(t, handler, http.MethodPatch, "/api/items/tt9100004", strings.NewReader(
		`{"operation_id":"notes-after-broken-wal","notes":"recovered"}`))
	require.Equal(t, http.StatusOK, patched.Code, patched.Body.String())

	_, err := os.Stat(filepath.Join(storageDir, storage.PatchWALFilename))
	require.True(t, os.IsNotExist(err), "the quarantined intent must leave the live path")
	recovered, err := os.ReadDir(filepath.Join(storageDir, storage.LocalStateRecoveryDirName))
	require.NoError(t, err)
	require.Len(t, recovered, 1)

	listed := do(t, handler, http.MethodGet, "/api/items/tt9100004", nil)
	require.Equal(t, http.StatusOK, listed.Code)
	require.Contains(t, listed.Body.String(), `"notes":"recovered"`)
}

func TestPatchLocalStatePreservesUnknownFieldsAndRejectsFutureRevision(t *testing.T) {
	root := t.TempDir()
	path := storage.LocalStatePath(root)
	require.NoError(t, os.WriteFile(path, []byte(`{"revision":1,"future_root":{"keep":true},"items":{"tt1":{"future_item":7,"collection":"old"}}}`), 0o644))
	state := storage.LoadLocalState(root)
	item := state.Items["tt1"]
	item.Collection = "new"
	state.Items["tt1"] = item
	require.NoError(t, storage.SaveLocalState(root, state))
	data, err := os.ReadFile(path)
	require.NoError(t, err)
	require.Contains(t, string(data), `"future_root":{"keep":true}`)
	require.Contains(t, string(data), `"future_item":7`)
	require.Contains(t, string(data), `"collection":"new"`)

	future := []byte(`{"revision":2,"future_root":true,"items":{}}`)
	require.NoError(t, os.WriteFile(path, future, 0o644))
	require.Error(t, storage.SaveLocalState(root, state))
	data, err = os.ReadFile(path)
	require.NoError(t, err)
	require.Equal(t, future, data)
}

func TestLocalStatePatchChangesWatchlistRevision(t *testing.T) {
	handler, _, _ := setupTestApp(t)
	created := do(t, handler, http.MethodPost, "/api/items", strings.NewReader(`{"id":"tt9100100","type":"book","title":"Book"}`))
	require.Equal(t, http.StatusCreated, created.Code)
	before := do(t, handler, http.MethodGet, "/api/items", nil)
	revision := before.Header().Get("X-Watchlist-Revision")
	require.NotEmpty(t, revision)
	patched := do(t, handler, http.MethodPatch, "/api/items/tt9100100", strings.NewReader(`{"operation_id":"local-revision-patch","collection":"Shelf"}`))
	require.Equal(t, http.StatusOK, patched.Code)
	after := do(t, handler, http.MethodGet, "/api/items", nil)
	require.NotEqual(t, revision, after.Header().Get("X-Watchlist-Revision"))
}

func TestMachineLocalStateIgnoresConfigRootLegacyFile(t *testing.T) {
	root := t.TempDir()
	stateDir := t.TempDir()
	legacyPath := filepath.Join(root, storage.LocalStateFilename)
	legacy := []byte(`{"revision":1,"items":{"tt9200003":{"collection":"Legacy Shelf"}},"ignored_kindle_books":[]}`)
	require.NoError(t, os.WriteFile(legacyPath, legacy, 0o600))
	storage.SetStorageConfig(&core.StorageConfig{BaseDir: root, StateDir: stateDir})
	t.Cleanup(func() { storage.SetStorageConfig(nil); core.SetEventStore(nil) })
	activePath := storage.LocalStatePath(root)
	require.NoError(t, os.MkdirAll(filepath.Dir(activePath), 0o700))
	active := []byte(`{"revision":1,"items":{"tt9200003":{"collection":"Current Shelf"}},"ignored_kindle_books":[]}`)
	require.NoError(t, os.WriteFile(activePath, active, 0o600))

	state := storage.LoadLocalState(root)
	require.Equal(t, "Current Shelf", state.Items["tt9200003"].Collection)
	activeBytes, err := os.ReadFile(activePath)
	require.NoError(t, err)
	require.Equal(t, active, activeBytes)
	stillPresent, err := os.ReadFile(legacyPath)
	require.NoError(t, err)
	require.Equal(t, legacy, stillPresent, "the tracked legacy file is left untouched and unread")
}

// The file's bytes are hashed into the revision clients poll
// (decorateWatchlistRevision), so a save that changes nothing must not look like
// a change: json/v2 iterates maps randomly unless told otherwise.
func TestSaveLocalStateRewritesIdenticalBytes(t *testing.T) {
	root := t.TempDir()
	state := storage.LocalState{
		Revision: storage.LocalStateRevision,
		Items: map[string]storage.LocalItemState{
			"tt9300001": {Collection: "a", LastRead: "2026-01-01", Poster: "auto"},
			"tt9300002": {Collection: "b", LastRead: "2026-01-02", Poster: "review"},
			"tt9300003": {Collection: "c", LastRead: "2026-01-03", Poster: "manual"},
			"tt9300004": {Collection: "d", LastRead: "2026-01-04", Poster: "auto"},
		},
		IgnoredKindleBooks: []string{"tt9300004"},
	}
	require.NoError(t, storage.SaveLocalState(root, state))
	first, err := os.ReadFile(storage.LocalStatePath(root))
	require.NoError(t, err)
	revision := app.DecorateWatchlistRevision(root, "journal-revision")

	for save := 0; save < 4; save++ {
		require.NoError(t, storage.SaveLocalState(root, state))
		next, err := os.ReadFile(storage.LocalStatePath(root))
		require.NoError(t, err)
		require.Equal(t, string(first), string(next), "save %d rewrote a different byte order", save)
		require.Equal(t, revision, app.DecorateWatchlistRevision(root, "journal-revision"))
	}
}

func TestSaveLocalStateKeepsLegacyNullSliceEncoding(t *testing.T) {
	root := t.TempDir()
	state := storage.LocalState{
		Revision: storage.LocalStateRevision,
		Items:    map[string]storage.LocalItemState{},
	}
	require.NoError(t, storage.SaveLocalState(root, state))
	data, err := os.ReadFile(storage.LocalStatePath(root))
	require.NoError(t, err)
	require.Contains(t, string(data), `"ignored_kindle_books":null`)
}
