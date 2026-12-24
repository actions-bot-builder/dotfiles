package watchlist

import (
	"net/http"
	"net/http/httptest"
	"strings"
	"testing"

	app "github.com/actions-bot-builder/dotfiles/watchlistd/app"
	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	"github.com/stretchr/testify/require"
)

func requestWithRevision(method, target, revision string) *http.Request {
	request := newTestRequest(method, target, nil)
	if revision != "" {
		request.Header.Set(app.ContractRevisionHeader, revision)
	}
	return request
}

func TestContractRevisionMiddlewareRejectsMismatchedWrites(t *testing.T) {
	handler, _, _ := setupTestApp(t)
	const (
		serverRevision = "sha256:server-build"
		clientRevision = "sha256:old-client"
		id             = "tt9900004"
	)
	withContractRevision(t, serverRevision)

	// A client built for another contract is refused before validation or
	// storage, even when its request body is unusable.
	malformed := newTestRequest(http.MethodPost, "/api/items", strings.NewReader("{"))
	malformed.Header.Set(app.ContractRevisionHeader, clientRevision)
	recorder := httptest.NewRecorder()
	handler.ServeHTTP(recorder, malformed)
	requireStatus(t, recorder, http.StatusUpgradeRequired)
	require.Equal(t, serverRevision, recorder.Header().Get(app.ContractRevisionHeader))
	payload := decodeJSON[struct {
		Code    string `json:"code"`
		Message string `json:"message"`
	}](t, recorder)
	require.Equal(t, string(core.ApiErrorContractMismatch), payload.Code)
	require.Contains(t, payload.Message, serverRevision)
	require.Contains(t, payload.Message, clientRevision)

	// Writes that would mutate shared state are refused; reads stay available.
	for _, request := range []struct {
		method string
		target string
	}{
		{http.MethodPost, "/api/hidden/" + id},
		{http.MethodPatch, "/api/items/" + id},
		{http.MethodPut, "/api/custom-order"},
		{http.MethodDelete, "/api/items/" + id},
		{http.MethodDelete, "/api/ignored/" + id},
	} {
		recorder = httptest.NewRecorder()
		handler.ServeHTTP(recorder, requestWithRevision(request.method, request.target, clientRevision))
		requireStatus(t, recorder, http.StatusUpgradeRequired)
	}
	hidden := do(t, handler, http.MethodGet, "/api/hidden", nil)
	requireStatus(t, hidden, http.StatusOK)
	require.JSONEq(t, `[]`, hidden.Body.String())
	read := httptest.NewRecorder()
	handler.ServeHTTP(read, requestWithRevision(http.MethodGet, "/api/hidden", clientRevision))
	requireStatus(t, read, http.StatusOK)

	// The matching revision and legacy headerless clients still pass through
	// to the normal handler.
	matching := httptest.NewRecorder()
	handler.ServeHTTP(matching, requestWithRevision(http.MethodPost, "/api/hidden/"+id, serverRevision))
	requireStatus(t, matching, http.StatusOK)
	legacyID := "tt9900005"
	requireStatus(t, do(t, handler, http.MethodPost, "/api/hidden/"+legacyID, nil), http.StatusOK)
	hidden = do(t, handler, http.MethodGet, "/api/hidden", nil)
	requireStatus(t, hidden, http.StatusOK)
	require.ElementsMatch(t, []string{id, legacyID}, decodeJSON[[]string](t, hidden))
}

func TestContractRevisionMiddlewareAllowsWritesFromUnstampedDaemons(t *testing.T) {
	for _, revision := range []string{"", "unknown"} {
		t.Run("revision="+revision, func(t *testing.T) {
			handler, _, _ := setupTestApp(t)
			withContractRevision(t, revision)

			recorder := httptest.NewRecorder()
			handler.ServeHTTP(recorder,
				requestWithRevision(http.MethodPost, "/api/hidden/tt9900006", "sha256:any-client"))
			requireStatus(t, recorder, http.StatusOK)
		})
	}
}
