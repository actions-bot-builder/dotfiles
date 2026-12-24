// Wires the generated strict server and its request validator into net/http.

package app

import (
	"context"
	"fmt"
	"net/http"

	catalogue "github.com/actions-bot-builder/dotfiles/watchlistd/catalogue"
	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	lanpkg "github.com/actions-bot-builder/dotfiles/watchlistd/media/lan"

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
	ServeWatchlistEvents(handler.daemonCtx, w, r)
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
func NewWatchlistHandlerWithLAN(daemonCtx context.Context, cfg *config.Settings, lan *lanpkg.LANService, health ...*core.BackgroundHealth) (http.Handler, error) {
	itemRatings := catalogue.NewItemRatingsCacheAt(core.GetProviderCheckCachePath(catalogue.ItemRatingsFileName))
	handler, _, err := NewWatchlistRouterWithLAN(daemonCtx, cfg, lan, itemRatings, health...)
	return handler, err
}

// newWatchlistRouterWithLAN also returns the server behind the router, so the
// daemon can hand it the control actions only the daemon can run.
func NewWatchlistRouterWithLAN(daemonCtx context.Context, cfg *config.Settings, lan *lanpkg.LANService, itemRatings *catalogue.ItemRatingsCache, health ...*core.BackgroundHealth) (http.Handler, *WatchlistServer, error) {
	document, err := watchlistapi.GetSpec()
	if err != nil {
		return nil, nil, fmt.Errorf("load generated watchlist OpenAPI contract: %w", err)
	}
	if err := document.Validate(context.Background()); err != nil {
		return nil, nil, fmt.Errorf("validate watchlist OpenAPI contract: %w", err)
	}
	routes := LoadSpecRoutes(document)
	if len(routes) == 0 {
		return nil, nil, fmt.Errorf("generated watchlist OpenAPI contract declares no operations")
	}

	server := NewWatchlistServer(daemonCtx, cfg, itemRatings)
	server.Lan = lan
	if len(health) > 0 {
		server.Health = health[0]
	}
	strict := watchlistapi.NewStrictHandlerWithOptions(server, nil, watchlistapi.StrictHTTPServerOptions{
		RequestErrorHandlerFunc: func(w http.ResponseWriter, r *http.Request, err error) {
			WriteGeneratedRequestError(w, r, core.ApiErrorInvalidRequest, err)
		},
		ResponseErrorHandlerFunc: func(w http.ResponseWriter, _ *http.Request, err error) {
			core.WriteAPIError(w, http.StatusInternalServerError, core.ApiErrorResponseEncodeFailed, err.Error())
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
			WriteGeneratedRequestError(w, r, core.ApiErrorInvalidRequest, err)
		},
	})
	return apiErrorLoggingMiddleware(limitTorrentUpload(generated)), server, nil
}
