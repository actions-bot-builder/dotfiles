package watchlist

import (
	"testing"

	storage "github.com/actions-bot-builder/dotfiles/watchlistd/storage"
	"github.com/stretchr/testify/require"
)

// The daemon calls CleanupMemory from a ten-minute timer and around each provider
// cycle; on an idle heap that must not cost a collection at all.
func TestForcedCollectionOnlyRunsOnALargeHeap(t *testing.T) {
	require.False(t, storage.NeedsForcedCollection(0))
	require.False(t, storage.NeedsForcedCollection(storage.ForcedCollectionFloor-1))
	require.True(t, storage.NeedsForcedCollection(storage.ForcedCollectionFloor))
	require.True(t, storage.NeedsForcedCollection(storage.ForcedCollectionFloor*4))
}
