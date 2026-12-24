package watchlist

import (
	"net/http"
	"os"
	"path/filepath"
	"testing"

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	watchlistpkg "github.com/actions-bot-builder/dotfiles/watchlistd/watchlist"
	"github.com/stretchr/testify/require"
)

func TestAPIHiddenIsIndependentOfWatchlistAndIgnored(t *testing.T) {
	handler, _, _ := setupTestApp(t)
	const id = "tt9900002"
	addItem(t, handler, core.CreateItemPayload{ID: id, Title: "Example Novel C: Part Two", Type: core.MediaTypeMovie})
	requireStatus(t, do(t, handler, http.MethodPost, "/api/ignored/"+id, nil), http.StatusOK)

	initial := do(t, handler, http.MethodGet, "/api/hidden", nil)
	requireStatus(t, initial, http.StatusOK)
	require.JSONEq(t, `[]`, initial.Body.String())
	revision := do(t, handler, http.MethodGet, "/api/revision", nil)
	requireStatus(t, revision, http.StatusOK)

	requireStatus(t, do(t, handler, http.MethodPost, "/api/hidden/TT9900004", nil), http.StatusOK)
	requireStatus(t, do(t, handler, http.MethodPost, "/api/hidden/"+id, nil), http.StatusOK)
	hidden := do(t, handler, http.MethodGet, "/api/hidden", nil)
	requireStatus(t, hidden, http.StatusOK)
	require.Equal(t, []string{id, "tt9900004"}, decodeJSON[[]string](t, hidden))

	items := do(t, handler, http.MethodGet, "/api/items", nil)
	requireStatus(t, items, http.StatusOK)
	require.Len(t, decodeJSON[[]core.MediaItem](t, items), 1)
	require.Equal(t, revision.Body.String(), do(t, handler, http.MethodGet, "/api/revision", nil).Body.String())

	requireStatus(t, do(t, handler, http.MethodDelete, "/api/hidden/"+id, nil), http.StatusNoContent)
	requireStatus(t, do(t, handler, http.MethodDelete, "/api/hidden/"+id, nil), http.StatusNoContent)
	require.Equal(t, []string{"tt9900004"},
		decodeJSON[[]string](t, do(t, handler, http.MethodGet, "/api/hidden", nil)))
	ignored := do(t, handler, http.MethodGet, "/api/ignored", nil)
	requireStatus(t, ignored, http.StatusOK)
	require.Equal(t, []string{id}, decodeJSON[[]string](t, ignored))
}

func TestAPIHiddenRejectsInvalidIDAndPreservesCorruptFile(t *testing.T) {
	handler, dir, _ := setupTestApp(t)
	requireStatus(t, do(t, handler, http.MethodPost, "/api/hidden/invalid.id", nil), http.StatusBadRequest)

	path := filepath.Join(dir, watchlistpkg.HiddenFilename)
	const invalid = `{"tt9900002": true}`
	require.NoError(t, os.WriteFile(path, []byte(invalid), 0o644))
	requireStatus(t, do(t, handler, http.MethodGet, "/api/hidden", nil), http.StatusInternalServerError)
	requireStatus(t, do(t, handler, http.MethodPost, "/api/hidden/tt9900002", nil), http.StatusInternalServerError)
	data, err := os.ReadFile(path)
	require.NoError(t, err)
	require.Equal(t, invalid, string(data))
}
