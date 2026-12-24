//go:build linux

package watchlist

import (
	"testing"

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	watchorder "github.com/actions-bot-builder/dotfiles/watchlistd/watchorder"
	"github.com/stretchr/testify/require"
)

func TestWatchOrdersWriteLockAlsoHoldsStorageRootLock(t *testing.T) {
	baseDir := t.TempDir()
	unlock, err := watchorder.LockWatchOrders(baseDir)
	require.NoError(t, err)
	defer unlock()

	otherUnlock, err := core.TryAcquireWatchlistLock(baseDir)
	require.Error(t, err, "watch-order writes must share the root lock used by dotfiles Git sync")
	if otherUnlock != nil {
		otherUnlock()
	}
}
