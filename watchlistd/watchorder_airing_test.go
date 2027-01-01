package watchlist

import (
	"testing"

	"github.com/actions-bot-builder/dotfiles/watchlistd/anilist"
	watchorder "github.com/actions-bot-builder/dotfiles/watchlistd/watchorder"
	"github.com/stretchr/testify/assert"
	"github.com/stretchr/testify/require"
)

// A split cour can come back as two rows for the same season with the same
// premiere date. The row already on the list has to keep winning: the pick names
// the AniList id whose episodes get polled, so switching to a row a later refresh
// appended would silently move the poll to a different id.
func TestFormatFuzzyDateYearOnlyNormalizesToYearEnd(t *testing.T) {
	require.Equal(t, "2028-12-31", watchorder.FormatFuzzyDate(2028, 0, 0))
	require.Equal(t, "2028-12-31", watchorder.FormatFuzzyDate(2028, 1, 1))
	require.Equal(t, "2028-12-31", watchorder.FormatFuzzyDate(2028, 1, 0))
	require.Equal(t, "2028-01-15", watchorder.FormatFuzzyDate(2028, 1, 15))
	require.Equal(t, "2028-04-01", watchorder.FormatFuzzyDate(2028, 4, 0))
	require.Equal(t, "2028-10-12", watchorder.FormatFuzzyDate(2028, 10, 12))
	require.Equal(t, "", watchorder.FormatFuzzyDate(0, 0, 0))
}

func TestLatestAiringByFormatKeepsTheStoredRowOnADateTie(t *testing.T) {
	record := watchorder.WatchOrderRecord{Items: []watchorder.WatchOrderStoredEntry{
		watchorder.EntryFromNode(watchorder.WatchOrderNode{ID: 213805, TitleEnglish: "Show Season 2",
			Format: anilist.MediaFormatTv, Status: anilist.MediaStatusReleasing, StartDate: "2026-10-01"},
			watchorder.WatchOrderSectionMain, 0, false, ""),
		watchorder.EntryFromNode(watchorder.WatchOrderNode{ID: 213806, TitleEnglish: "Show Season 2",
			Format: anilist.MediaFormatTv, Status: anilist.MediaStatusReleasing, StartDate: "2026-10-01"},
			watchorder.WatchOrderSectionMain, 0, false, ""),
	}}

	node, ok := watchorder.LatestAiringSeason(record)
	require.True(t, ok)
	assert.Equal(t, uint64(213805), node.ID,
		"a duplicate row with the same season and premiere date must not replace the stored one")
}
