package watchlist

import (
	"context"
	"net/http/httptest"
	"testing"

	"github.com/stretchr/testify/require"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
)

func newContractServer(t *testing.T) (*watchlistapi.ClientWithResponses, string) {
	t.Helper()
	handler, _, _ := setupTestApp(t)
	server := httptest.NewServer(handler)
	t.Cleanup(server.Close)
	client, err := watchlistapi.NewClientWithResponses(server.URL)
	require.NoError(t, err)
	return client, server.URL
}

func newContractClient(t *testing.T) *watchlistapi.ClientWithResponses {
	t.Helper()
	client, _ := newContractServer(t)
	return client
}

func mustList(t *testing.T, client *watchlistapi.ClientWithResponses) *watchlistapi.ListItemsResponse {
	t.Helper()
	list, err := client.ListItemsWithResponse(context.Background(), &watchlistapi.ListItemsParams{})
	require.NoError(t, err)
	require.NotNil(t, list.JSON200)
	return list
}
