// Releases idle provider connections and reclaims heap memory on maintenance passes.

package app

import (
	"runtime/debug"

	catalogue "github.com/actions-bot-builder/dotfiles/watchlistd/catalogue"
	lan "github.com/actions-bot-builder/dotfiles/watchlistd/media/lan"
	storage "github.com/actions-bot-builder/dotfiles/watchlistd/storage"
)

func CleanupMemory() {
	catalogue.CloseIdleConnections()
	lan.PruneExpiredLocalPathCache()
	if !storage.NeedsForcedCollection(storage.HeapAllocBytes()) {
		return
	}
	// FreeOSMemory collects before it returns pages, so a separate runtime.GC()
	// only added a second stop-the-world pause to every call.
	debug.FreeOSMemory()
}
