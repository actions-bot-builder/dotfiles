package watchlist

import (
	"encoding/json/v2"
	"errors"
	"net/http"
	"net/http/httptest"
	"strings"
	"testing"

	"github.com/stretchr/testify/require"
)

func TestGeneratedRequestErrorsUseTorrentResponseForTorrentRoutes(t *testing.T) {
	for _, pattern := range []string{
		"GET /api/torrents",
		"POST /api/torrents",
		"GET /api/torrents/search",
		"GET /api/torrents/{hash}",
		"DELETE /api/torrents/{hash}",
	} {
		t.Run(pattern, func(t *testing.T) {
			method, path, ok := strings.Cut(pattern, " ")
			require.True(t, ok)
			target := strings.ReplaceAll(path, "{hash}", "ab12")
			request := httptest.NewRequest(method, target, nil)
			request.Pattern = pattern
			recorder := httptest.NewRecorder()

			writeGeneratedRequestError(recorder, request, apiErrorInvalidRequest, errors.New("invalid request"))

			require.Equal(t, http.StatusBadRequest, recorder.Code)
			var response torrentErrorResponse
			require.NoError(t, json.Unmarshal(recorder.Body.Bytes(), &response))
			require.Equal(t, "invalid request", response.Error)
		})
	}
}
