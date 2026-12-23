//go:build linux

package watchlist

import (
	"testing"

	"github.com/stretchr/testify/require"
)

func TestTryAcquireWatchlistLockIsExclusive(t *testing.T) {
	lockDir := t.TempDir()
	release, err := tryAcquireWatchlistLock(lockDir)
	require.NoError(t, err)
	defer func() {
		if release != nil {
			release()
		}
	}()

	_, err = tryAcquireWatchlistLock(lockDir)
	require.Error(t, err)

	release()
	release = nil
	release, err = tryAcquireWatchlistLock(lockDir)
	require.NoError(t, err)
}
