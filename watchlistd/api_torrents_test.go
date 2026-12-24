package watchlist

import (
	"testing"

	app "github.com/actions-bot-builder/dotfiles/watchlistd/app"
	streaming "github.com/actions-bot-builder/dotfiles/watchlistd/streaming"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
	"github.com/stretchr/testify/require"
)

func TestAPITorrentStatusMapsFilesAndOptionalText(t *testing.T) {
	status := app.ApiTorrentStatus(streaming.TorrentStatus{
		Hash: "abc123", Name: "Release", Title: "Display title", TorrentSize: 64,
		Files: []streaming.TorrentFileStatus{{ID: 1, Path: "movie.mkv", Length: 64}},
	})

	require.Equal(t, "abc123", status.Hash)
	require.Equal(t, "Release", *status.Name)
	require.Equal(t, "Display title", *status.Title)
	require.Equal(t, int64(64), status.TorrentSize)
	require.NotNil(t, status.FileStats)
	require.Equal(t, []watchlistapi.TorrentFileStatus{{Id: 1, Path: "movie.mkv", Length: 64}}, *status.FileStats)

	empty := app.ApiTorrentStatus(streaming.TorrentStatus{Hash: "abc123"})
	require.Nil(t, empty.Name)
	require.Nil(t, empty.Title)
	require.Nil(t, empty.FileStats)
}

func TestAPITorrentSearchResponseKeepsEngineAndEmptyArrays(t *testing.T) {
	search := app.ApiTorrentSearchResponse(streaming.TorrentSearchResponse{
		Results: []streaming.TorrentSearchResult{{
			Name: "Release", SizeBytes: 1200, Seeders: 4, Leechers: 2,
			Source: "magnet:?xt=urn:btih:abc123", Engine: streaming.TorrentSearchEngineNyaa,
		}},
	})
	require.Len(t, search.Results, 1)
	require.Equal(t, "Release", search.Results[0].Name)
	require.Equal(t, int64(1200), search.Results[0].SizeBytes)
	require.Equal(t, watchlistapi.Nyaa, search.Results[0].Engine)
	require.Empty(t, search.Warnings)

	empty := app.ApiTorrentSearchResponse(streaming.TorrentSearchResponse{})
	require.NotNil(t, empty.Results)
	require.NotNil(t, empty.Warnings)
	require.Empty(t, empty.Results)
	require.Empty(t, empty.Warnings)
}
