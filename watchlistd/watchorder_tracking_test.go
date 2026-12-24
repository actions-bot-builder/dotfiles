package watchlist

import (
	"os"
	"path/filepath"
	"testing"

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	watchorder "github.com/actions-bot-builder/dotfiles/watchlistd/watchorder"
	"github.com/stretchr/testify/require"
)

func TestTrackedSideConfigReadsWatchlistIDs(t *testing.T) {
	setupEventStoreTest(t)
	root := core.GetBaseDir()
	require.NoError(t, os.WriteFile(filepath.Join(root, core.MymediaConfigFilename),
		[]byte(`{"watch_order_track_manga":[" tt992201 "],"watch_order_track_anime":["tt992202"]}`), 0o644))

	tracking := watchorder.LoadWatchOrderTracking(root)
	require.Equal(t, []string{" tt992201 "}, tracking.Manga)
	require.True(t, tracking.Tracks(tracking.Manga, "TT992201"))
	require.False(t, tracking.Tracks(tracking.Manga, "tt999999"))

	video := core.MediaItem{ID: "tt992201", Type: core.MediaTypeTV}
	reading := watchorder.WatchOrderStoredEntry{Section: watchorder.WatchOrderSectionReading}
	main := watchorder.WatchOrderStoredEntry{Section: watchorder.WatchOrderSectionMain}
	require.True(t, watchorder.WatchOrderTracksSide(reading, &video, tracking),
		"the anime's manga side is tracked once the title is opted in")
	require.True(t, watchorder.WatchOrderTracksSide(main, &video, tracking))

	manga := core.MediaItem{ID: "tt992203", Type: core.MediaTypeManga}
	require.True(t, watchorder.WatchOrderTracksSide(reading, &manga, tracking),
		"the side of the opened item is always tracked")
	require.False(t, watchorder.WatchOrderTracksSide(main, &manga, tracking),
		"the other side needs its own opt-in")

	require.True(t, watchorder.WatchOrderTracksSide(main, &core.MediaItem{ID: "tt992204", Type: core.MediaTypeManga},
		watchorder.WatchOrderTracking{Anime: []string{"tt992204"}}))
	require.False(t, watchorder.WatchOrderTracksSide(main, &core.MediaItem{ID: "tt992204", Type: core.MediaTypeManga},
		watchorder.WatchOrderTracking{Anime: []string{"tt992205"}}))
}
