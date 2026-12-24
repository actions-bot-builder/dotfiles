// Rejects mutating requests from clients built for a different data contract.

package app

import (
	"fmt"
	"net/http"
	"strings"

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	"github.com/actions-bot-builder/dotfiles/watchlistd/internal/version"
)

const ContractRevisionHeader = "X-Contract-Revision"

// contractRevisionMiddleware keeps an outdated client from overwriting shared
// state after either side was updated while it was running. Reads stay open so
// the client can still display its cached view and tell the user to update.
//
// Requests without the header are legacy clients and browser userscripts; they
// still pass. The native client sends the header for every generated call and
// the local /version gate refuses mismatched builds at startup.
func contractRevisionMiddleware(next http.Handler) http.Handler {
	return http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		switch r.Method {
		case http.MethodGet, http.MethodHead, http.MethodOptions:
			next.ServeHTTP(w, r)
			return
		}
		serverRevision := strings.TrimSpace(version.ContractRevision)
		if !version.IsStampedRevision(serverRevision) {
			next.ServeHTTP(w, r)
			return
		}
		clientRevision := strings.TrimSpace(r.Header.Get(ContractRevisionHeader))
		if clientRevision == "" || clientRevision == serverRevision {
			next.ServeHTTP(w, r)
			return
		}
		w.Header().Set(ContractRevisionHeader, serverRevision)
		core.WriteAPIError(w, http.StatusUpgradeRequired, core.ApiErrorContractMismatch,
			fmt.Sprintf("watchlistd serves contract %s but the client was built for %s; update MyMedia",
				serverRevision, clientRevision))
	})
}
