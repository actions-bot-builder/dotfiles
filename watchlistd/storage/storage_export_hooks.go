// Storage-side history cache invalidation hook implementation.

package storage

import (
	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
)

// InvalidateWatchHistoryCache drops the store's in-memory view after a history export.
func InvalidateWatchHistoryCache() {
	store, ok := core.CurrentEventStore().(*JSONLStore)
	if !ok {
		return
	}
	store.InvalidateCache()
	core.GlobalHub.Broadcast()
}
