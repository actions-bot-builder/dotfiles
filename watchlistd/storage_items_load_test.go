package watchlist

import (
	"testing"

	"github.com/stretchr/testify/require"
)

// The daemon calls CleanupMemory from a ten-minute timer and around each provider
// cycle; on an idle heap that must not cost a collection at all.
func TestForcedCollectionOnlyRunsOnALargeHeap(t *testing.T) {
	require.False(t, needsForcedCollection(0))
	require.False(t, needsForcedCollection(forcedCollectionFloor-1))
	require.True(t, needsForcedCollection(forcedCollectionFloor))
	require.True(t, needsForcedCollection(forcedCollectionFloor*4))
}
