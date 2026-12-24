package watchlist

import (
	"net/http"
	"testing"

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	storage "github.com/actions-bot-builder/dotfiles/watchlistd/storage"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
	"github.com/stretchr/testify/require"
)

func TestSeriesGraphOverridesEndpointsPersistOnTheDaemon(t *testing.T) {
	handler, _, _ := setupTestApp(t)

	recorder := doJSON(t, handler, http.MethodPut, "/api/shows/overrides/tt_Make_Default",
		watchlistapi.SeriesGraphOverride{ShowId: 1399})
	requireStatus(t, recorder, http.StatusOK)

	recorder = do(t, handler, http.MethodGet, "/api/shows/overrides", nil)
	requireStatus(t, recorder, http.StatusOK)
	overrides := decodeJSON[watchlistapi.SeriesGraphOverrides](t, recorder)
	require.Equal(t, map[string]int64{"tt_make_default": 1399}, overrides.Overrides)

	state := storage.LoadLocalState(core.GetBaseDir())
	require.Equal(t, int64(1399), state.SeriesGraphOverrides["tt_make_default"])

	recorder = do(t, handler, http.MethodDelete, "/api/shows/overrides/tt_make_default", nil)
	requireStatus(t, recorder, http.StatusOK)
	recorder = do(t, handler, http.MethodGet, "/api/shows/overrides", nil)
	requireStatus(t, recorder, http.StatusOK)
	overrides = decodeJSON[watchlistapi.SeriesGraphOverrides](t, recorder)
	require.Empty(t, overrides.Overrides)
}

func TestSetSeriesGraphOverrideRejectsNonPositiveShowID(t *testing.T) {
	handler, _, _ := setupTestApp(t)

	recorder := doJSON(t, handler, http.MethodPut, "/api/shows/overrides/tt_show",
		watchlistapi.SeriesGraphOverride{ShowId: 0})
	requireStatus(t, recorder, http.StatusBadRequest)
}
