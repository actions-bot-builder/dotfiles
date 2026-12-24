// Registers feature-layer hooks that lower packages cannot import directly.

package app

import (
	"github.com/actions-bot-builder/dotfiles/watchlistd/catalogue"
	history "github.com/actions-bot-builder/dotfiles/watchlistd/media/history"
	"github.com/actions-bot-builder/dotfiles/watchlistd/storage"
	"github.com/actions-bot-builder/dotfiles/watchlistd/watchorder"
)

func init() {
	storage.SetShowMetadataRefresher(catalogue.RefreshShowTVMaze)
	history.SetHistoryItemsLoader(storage.LoadItems)
	history.SetWatchHistoryCacheInvalidator(storage.InvalidateWatchHistoryCache)
	storage.SetLinkedRowHooks(watchorder.PendingLinkedRowMatches, watchorder.ClearPendingLinkedRow)
	storage.SetWatchOrderOwnedSeasonsProvider(watchorder.WatchOrderOwnedSeasons)
}
