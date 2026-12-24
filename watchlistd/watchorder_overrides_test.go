package watchlist

import (
	"testing"

	watchorder "github.com/actions-bot-builder/dotfiles/watchlistd/watchorder"
	"github.com/stretchr/testify/require"
)

// The stored and the API maps are the same data under two key types, and the
// round trip has to preserve the difference between "no overrides at all" and
// "this entry has none": the first means untouched, the second means cleared.
func TestWatchOrderOverridesRoundTripSeparatesNilFromEmpty(t *testing.T) {
	require.Nil(t, watchorder.WatchOrderOverridesToAPI(nil))
	require.Nil(t, watchorder.WatchOrderOverridesFromAPI(nil))

	empty := map[string]map[watchorder.WatchOrderOverrideField]string{"42": nil}
	viaAPI := watchorder.WatchOrderOverridesToAPI(empty)
	require.Contains(t, viaAPI, "42")
	require.Nil(t, viaAPI["42"])

	converted := watchorder.WatchOrderOverridesFromAPI(viaAPI)
	require.Contains(t, converted, "42", "an entry with no overrides must survive the conversion")
	require.Nil(t, converted["42"])
}

func TestWatchOrderOverridesRoundTripKeepsEveryField(t *testing.T) {
	stored := map[string]map[watchorder.WatchOrderOverrideField]string{
		"1": {
			watchorder.WatchOrderOverrideFieldFormat:            "movie",
			watchorder.WatchOrderOverrideFieldSection:           "specials",
			watchorder.WatchOrderOverrideFieldSeason:            "2",
			watchorder.WatchOrderOverrideFieldIgnored:           "true",
			watchorder.WatchOrderOverrideFieldLinkedWatchlistID: "7",
			watchorder.WatchOrderOverrideFieldSeen:              "2026-01-02T03:04:05Z",
		},
	}

	require.Equal(t, stored, watchorder.WatchOrderOverridesFromAPI(watchorder.WatchOrderOverridesToAPI(stored)),
		"a field dropped in either direction would silently discard the user's override")

	// The store decides what a field name means, so the conversion must not filter
	// by the fields this version happens to know about.
	unknown := map[string]map[string]string{"1": {"future_field": "kept"}}
	converted := watchorder.WatchOrderOverridesFromAPI(unknown)
	require.Equal(t, "kept", converted["1"][watchorder.WatchOrderOverrideField("future_field")])
}
