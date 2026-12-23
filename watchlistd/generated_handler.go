// Wires the generated strict server and its request validator into net/http.

package watchlist

import (
	"context"
	"fmt"
	"net/http"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
	"github.com/actions-bot-builder/dotfiles/watchlistd/internal/config"
)

// watchlistHTTPHandler adapts the strict server to the generated router; only
// operations needing the raw ResponseWriter are overridden.
type watchlistHTTPHandler struct {
	watchlistapi.ServerInterface
	daemonCtx context.Context
}

// SubscribeEvents streams server-sent events outside the strict interface,
// which has no ResponseWriter.
func (handler *watchlistHTTPHandler) SubscribeEvents(w http.ResponseWriter, r *http.Request) {
	serveWatchlistEvents(handler.daemonCtx, w, r)
}

// NewWatchlistHandler returns the API backed by the generated server, which
// owns routing, binding and serialization. Requests validate against the same
// OpenAPI document the router was generated from.
func NewWatchlistHandler(daemonCtx context.Context, cfg *config.Settings) (http.Handler, error) {
	return NewWatchlistHandlerWithLAN(daemonCtx, cfg, nil)
}

// NewWatchlistHandlerWithLAN also serves the local LAN control endpoints. The
// serving toggle asks other LAN machines to serve; it never starts this host's
// server. A nil service leaves them reporting an idle, peerless host.
func NewWatchlistHandlerWithLAN(daemonCtx context.Context, cfg *config.Settings, lan *LANService, health ...*backgroundHealth) (http.Handler, error) {
	itemRatings := newItemRatingsCacheAt(getProviderCheckCachePath(itemRatingsFileName))
	handler, _, err := newWatchlistRouterWithLAN(daemonCtx, cfg, lan, itemRatings, health...)
	return handler, err
}

// newWatchlistRouterWithLAN also returns the server behind the router, so the
// daemon can hand it the control actions only the daemon can run.
func newWatchlistRouterWithLAN(daemonCtx context.Context, cfg *config.Settings, lan *LANService, itemRatings *itemRatingsCache, health ...*backgroundHealth) (http.Handler, *watchlistServer, error) {
	document, err := watchlistapi.GetSpec()
	if err != nil {
		return nil, nil, fmt.Errorf("load generated watchlist OpenAPI contract: %w", err)
	}
	if err := document.Validate(context.Background()); err != nil {
		return nil, nil, fmt.Errorf("validate watchlist OpenAPI contract: %w", err)
	}
	routes := loadSpecRoutes(document)
	if len(routes) == 0 {
		return nil, nil, fmt.Errorf("generated watchlist OpenAPI contract declares no operations")
	}

	server := newWatchlistServer(daemonCtx, cfg, itemRatings)
	server.lan = lan
	if len(health) > 0 {
		server.health = health[0]
	}
	strict := watchlistapi.NewStrictHandlerWithOptions(server, nil, watchlistapi.StrictHTTPServerOptions{
		RequestErrorHandlerFunc: func(w http.ResponseWriter, r *http.Request, err error) {
			writeGeneratedRequestError(w, r, apiErrorInvalidRequest, err)
		},
		ResponseErrorHandlerFunc: func(w http.ResponseWriter, _ *http.Request, err error) {
			writeAPIError(w, http.StatusInternalServerError, apiErrorResponseEncodeFailed, err.Error())
		},
	})
	adapter := &watchlistHTTPHandler{ServerInterface: strict, daemonCtx: daemonCtx}
	mux := http.NewServeMux()
	generated := watchlistapi.HandlerWithOptions(adapter, watchlistapi.StdHTTPServerOptions{
		BaseRouter: mux,
		// The generated router wraps handlers in order, so the last entry runs
		// first and refuses incompatible writes before body validation.
		Middlewares: []watchlistapi.MiddlewareFunc{newRequestValidator(document, routes), localIntentMiddleware, contractRevisionMiddleware},
		ErrorHandlerFunc: func(w http.ResponseWriter, r *http.Request, err error) {
			writeGeneratedRequestError(w, r, apiErrorInvalidRequest, err)
		},
	})
	return apiErrorLoggingMiddleware(limitTorrentUpload(generated)), server, nil
}
