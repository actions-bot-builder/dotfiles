package watchlist

import (
	"os"
	"path/filepath"
	"testing"

	"github.com/stretchr/testify/require"
)

func TestTrackedSideConfigReadsWatchlistIDs(t *testing.T) {
	setupEventStoreTest(t)
	root := getBaseDir()
	require.NoError(t, os.WriteFile(filepath.Join(root, mymediaConfigFilename),
		[]byte(`{"watch_order_track_manga":[" tt992201 "],"watch_order_track_anime":["tt992202"]}`), 0o644))

	tracking := loadWatchOrderTracking(root)
	require.Equal(t, []string{" tt992201 "}, tracking.manga)
	require.True(t, tracking.tracks(tracking.manga, "TT992201"))
	require.False(t, tracking.tracks(tracking.manga, "tt999999"))

	video := MediaItem{ID: "tt992201", Type: MediaTypeTV}
	reading := WatchOrderStoredEntry{Section: WatchOrderSectionReading}
	main := WatchOrderStoredEntry{Section: WatchOrderSectionMain}
	require.True(t, watchOrderTracksSide(reading, &video, tracking),
		"the anime's manga side is tracked once the title is opted in")
	require.True(t, watchOrderTracksSide(main, &video, tracking))

	manga := MediaItem{ID: "tt992203", Type: MediaTypeManga}
	require.True(t, watchOrderTracksSide(reading, &manga, tracking),
		"the side of the opened item is always tracked")
	require.False(t, watchOrderTracksSide(main, &manga, tracking),
		"the other side needs its own opt-in")

	require.True(t, watchOrderTracksSide(main, &MediaItem{ID: "tt992204", Type: MediaTypeManga},
		watchOrderTracking{anime: []string{"tt992204"}}))
	require.False(t, watchOrderTracksSide(main, &MediaItem{ID: "tt992204", Type: MediaTypeManga},
		watchOrderTracking{anime: []string{"tt992205"}}))
}
