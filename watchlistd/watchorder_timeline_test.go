package watchlist

import (
	"testing"
	"time"

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	watchorder "github.com/actions-bot-builder/dotfiles/watchlistd/watchorder"
	"github.com/stretchr/testify/assert"
)

// Recency ordering reads one marker per item: the newest playback timestamp, or
// the edit stamp of a real progress mark when the item carries no playback time.
func TestLastWatchedMarkedAtOnlyCountsRealUserActions(t *testing.T) {
	updated := time.Date(2026, 11, 20, 10, 0, 0, 0, time.UTC)
	played := time.Date(2026, 11, 21, 23, 0, 0, 0, time.UTC)
	zeroProgress, threeWatched := uint32(0), uint32(3)

	cases := []struct {
		name string
		item *core.MediaItem
		want time.Time
	}{
		{
			name: "an absent item has no marker",
			item: nil,
			want: time.Time{},
		},
		{
			// Clearing the counter is not a viewing; dating it from UpdatedAt
			// would lift a never-watched show into the recency order.
			name: "a cleared progress counter is not a marker",
			item: &core.MediaItem{ID: "tt9300600", Progress: &zeroProgress, UpdatedAt: &updated},
			want: time.Time{},
		},
		{
			name: "a progress mark without playback dates the action",
			item: &core.MediaItem{ID: "tt9300600", Progress: &threeWatched, UpdatedAt: &updated},
			want: updated,
		},
		{
			name: "the playback timestamp wins over the edit stamp",
			item: &core.MediaItem{ID: "tt9300600", Progress: &threeWatched, UpdatedAt: &updated, LastWatchedAt: &played},
			want: played,
		},
	}

	for _, tc := range cases {
		t.Run(tc.name, func(t *testing.T) {
			assert.Equal(t, tc.want, watchorder.LastWatchedMarkedAt(tc.item))
		})
	}
}
