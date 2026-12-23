//go:build linux

package watchlist

import (
	"testing"

	"github.com/stretchr/testify/require"
)

func TestWatchOrdersWriteLockAlsoHoldsStorageRootLock(t *testing.T) {
	baseDir := t.TempDir()
	unlock, err := lockWatchOrders(baseDir)
	require.NoError(t, err)
	defer unlock()

	otherUnlock, err := tryAcquireWatchlistLock(baseDir)
	require.Error(t, err, "watch-order writes must share the root lock used by dotfiles Git sync")
	if otherUnlock != nil {
		otherUnlock()
	}
}
