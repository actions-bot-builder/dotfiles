package watchlist

import (
	"testing"

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	storage "github.com/actions-bot-builder/dotfiles/watchlistd/storage"
	"github.com/stretchr/testify/assert"
	"github.com/stretchr/testify/require"
)

// An air date only moves forward. A refresh that read a stale cache answers with
// an older episode than the one another pass already stored, and the stored date
// must survive: rewinding it makes a finished show look like it aired yesterday.
func TestMergeWatchOrderRefreshStateMovesTheAirDateForwardOnly(t *testing.T) {
	cases := []struct {
		name      string
		before    *string
		current   *string
		refreshed *string
		want      *string
	}{
		{
			name:   "a newer air date replaces the stored one",
			before: ptr("2026-11-01"), current: ptr("2026-11-02"), refreshed: ptr("2026-11-09"),
			want: ptr("2026-11-09"),
		},
		{
			name:   "a stale provider answer does not rewind it",
			before: ptr("2026-11-01"), current: ptr("2026-11-02"), refreshed: ptr("2026-10-20"),
			want: ptr("2026-11-02"),
		},
		{
			name:   "the first air date fills an empty field",
			before: nil, current: nil, refreshed: ptr("2026-11-09"),
			want: ptr("2026-11-09"),
		},
		{
			name:   "an unchanged answer leaves the stored date alone",
			before: ptr("2026-11-02"), current: ptr("2026-11-02"), refreshed: ptr("2026-11-02"),
			want: ptr("2026-11-02"),
		},
	}

	for _, tc := range cases {
		t.Run(tc.name, func(t *testing.T) {
			before := core.MediaItem{ID: "tt9300500", Type: core.MediaTypeTV, LastAirDate: core.ClonePointer(tc.before)}
			refreshed := before
			refreshed.LastAirDate = core.ClonePointer(tc.refreshed)
			current := before
			current.LastAirDate = core.ClonePointer(tc.current)

			storage.MergeWatchOrderRefreshState(&current, before, refreshed)

			require.NotNil(t, current.LastAirDate)
			assert.Equal(t, *tc.want, *current.LastAirDate)
		})
	}
}
