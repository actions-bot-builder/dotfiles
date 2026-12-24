package watchlist

import (
	"context"
	"net/http"
	"path/filepath"
	"testing"

	watchlistpkg "github.com/actions-bot-builder/dotfiles/watchlistd/watchlist"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
	"github.com/stretchr/testify/require"
)

func TestGeneratedClientPlaylistRoutesStoreEveryMediaIDInOneFile(t *testing.T) {
	client := newContractClient(t)
	ctx := context.Background()

	created, err := client.CreatePlaylistWithResponse(ctx, watchlistapi.CreatePlaylistJSONRequestBody{
		Name: "Reading and Watching",
	})
	require.NoError(t, err)
	require.Equal(t, http.StatusCreated, created.StatusCode())
	require.Equal(t, "Reading and Watching", created.JSON201.Name)
	require.Empty(t, created.JSON201.ItemIds)

	updated, err := client.SetPlaylistItemsWithResponse(ctx, "Reading and Watching",
		watchlistapi.SetPlaylistItemsJSONRequestBody{
			ItemIds: []string{"ol:OL123W", "tt1234567", "igdb:42"},
			Present: true,
		})
	require.NoError(t, err)
	require.Equal(t, http.StatusOK, updated.StatusCode())
	require.Equal(t, []string{"igdb:42", "ol:ol123w", "tt1234567"}, updated.JSON200.ItemIds)

	listed, err := client.GetPlaylistsWithResponse(ctx)
	require.NoError(t, err)
	require.Equal(t, http.StatusOK, listed.StatusCode())
	require.Len(t, listed.JSON200.Playlists, 1)
	require.Equal(t, "Reading and Watching", listed.JSON200.Playlists[0].Name)
	require.Equal(t, updated.JSON200.ItemIds, listed.JSON200.Playlists[0].ItemIds)

	path := filepath.Join(watchlistpkg.PlaylistsDir(), "Reading_and_Watching.json")
	require.FileExists(t, path)
	require.JSONEq(t,
		`{"name":"Reading and Watching","item_ids":["igdb:42","ol:ol123w","tt1234567"]}`,
		readFile(t, path))

	removed, err := client.DeletePlaylistWithResponse(ctx, "Reading and Watching")
	require.NoError(t, err)
	require.Equal(t, http.StatusNoContent, removed.StatusCode())
	require.NoFileExists(t, path)
}

func TestGeneratedClientPlaylistRoutesReturnContractErrors(t *testing.T) {
	client := newContractClient(t)
	ctx := context.Background()

	badName, err := client.CreatePlaylistWithResponse(ctx, watchlistapi.CreatePlaylistJSONRequestBody{
		Name: "../outside",
	})
	require.NoError(t, err)
	require.Equal(t, http.StatusBadRequest, badName.StatusCode())

	created, err := client.CreatePlaylistWithResponse(ctx, watchlistapi.CreatePlaylistJSONRequestBody{
		Name: "Weekend",
	})
	require.NoError(t, err)
	require.Equal(t, http.StatusCreated, created.StatusCode())

	duplicate, err := client.CreatePlaylistWithResponse(ctx,
		watchlistapi.CreatePlaylistJSONRequestBody{Name: "Weekend"})
	require.NoError(t, err)
	require.Equal(t, http.StatusConflict, duplicate.StatusCode())

	invalidItem, err := client.SetPlaylistItemsWithResponse(ctx, "Weekend",
		watchlistapi.SetPlaylistItemsJSONRequestBody{
			ItemIds: []string{"../outside"},
			Present: true,
		})
	require.NoError(t, err)
	require.Equal(t, http.StatusBadRequest, invalidItem.StatusCode())

	missing, err := client.DeletePlaylistWithResponse(ctx, "Missing")
	require.NoError(t, err)
	require.Equal(t, http.StatusNotFound, missing.StatusCode())
}
