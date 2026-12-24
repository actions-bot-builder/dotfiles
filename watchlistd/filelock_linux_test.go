//go:build linux

package watchlist

import (
	"testing"

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	"github.com/stretchr/testify/require"
)

func TestTryAcquireWatchlistLockIsExclusive(t *testing.T) {
	lockDir := t.TempDir()
	release, err := core.TryAcquireWatchlistLock(lockDir)
	require.NoError(t, err)
	defer func() {
		if release != nil {
			release()
		}
	}()

	_, err = core.TryAcquireWatchlistLock(lockDir)
	require.Error(t, err)

	release()
	release = nil
	release, err = core.TryAcquireWatchlistLock(lockDir)
	require.NoError(t, err)
}
