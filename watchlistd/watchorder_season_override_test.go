package watchlist

import (
	"testing"
	"time"

	"github.com/actions-bot-builder/dotfiles/watchlistd/anilist"
	"github.com/stretchr/testify/require"
)

func seasonOverrideTestRecord() WatchOrderRecord {
	return WatchOrderRecord{
		AniListID:   101,
		WatchlistID: "tt_season_override",
		Title:       "Override Show",
		Items: []WatchOrderStoredEntry{
			{ID: 101, TitleEnglish: "Override Show", Format: anilist.MediaFormatTv, Section: WatchOrderSectionMain,
				Status: anilist.MediaStatusReleasing, StartDate: "2020-01-01"},
			{ID: 102, TitleEnglish: "Override Show: The Next Chapter", Format: anilist.MediaFormatTv,
				Section: WatchOrderSectionMain, Status: anilist.MediaStatusReleasing, StartDate: "2020-09-01"},
			{ID: 103, TitleEnglish: "Override Show Season 3", Format: anilist.MediaFormatTv,
				Section: WatchOrderSectionMain, Status: anilist.MediaStatusFinished, StartDate: "2022-01-01"},
		},
	}
}

func TestSeasonOverrideWinsOverTitleHeuristics(t *testing.T) {
	record := seasonOverrideTestRecord()
	require.Equal(t, 1, BuildWatchOrderSeasons(record).NumberByEntry[102],
		"without a pin the sequel is read as part of season 1")

	record.Overrides = map[string]map[watchOrderOverrideField]string{"102": {watchOrderOverrideFieldSeason: "2"}}
	seasons := BuildWatchOrderSeasons(record)
	require.Equal(t, 1, seasons.NumberByEntry[101])
	require.Equal(t, 2, seasons.NumberByEntry[102])
	require.Equal(t, 3, seasons.NumberByEntry[103])
	require.Equal(t, 3, seasons.Count)

	merged, _ := MergeWatchOrderTimeline(timelineFromWatchOrder(record), record, time.Time{})
	require.Equal(t, "2", merged.Overrides["102"][watchOrderOverrideFieldSeason])
	require.Equal(t, 2, BuildWatchOrderSeasons(merged).NumberByEntry[102])
}

func TestSeasonOverrideCanExcludeARow(t *testing.T) {
	record := seasonOverrideTestRecord()
	record.Overrides = map[string]map[watchOrderOverrideField]string{"102": {watchOrderOverrideFieldSeason: "0"}}
	seasons := BuildWatchOrderSeasons(record)
	require.NotContains(t, seasons.NumberByEntry, uint64(102))
	require.Equal(t, 1, seasons.NumberByEntry[101])
	require.Equal(t, 3, seasons.NumberByEntry[103])
}

func TestSeasonOverrideOutsideProgressRangeIsIgnored(t *testing.T) {
	record := seasonOverrideTestRecord()
	record.Overrides = map[string]map[watchOrderOverrideField]string{"102": {watchOrderOverrideFieldSeason: "4294967296"}}
	season, pinned := watchOrderSeasonOverride(record, record.Items[1])
	require.False(t, pinned)
	require.Zero(t, season)
}

func TestLatestAiringUsesSeasonOverride(t *testing.T) {
	record := WatchOrderRecord{
		AniListID:   201,
		WatchlistID: "tt_airing_override",
		Title:       "Airing Override",
		Items: []WatchOrderStoredEntry{
			{ID: 201, TitleEnglish: "Airing Override Season 2", Format: anilist.MediaFormatTv,
				Section: WatchOrderSectionMain, Status: anilist.MediaStatusReleasing, StartDate: "2024-01-01"},
			{ID: 202, TitleEnglish: "Airing Override", Format: anilist.MediaFormatTv,
				Section: WatchOrderSectionMain, Status: anilist.MediaStatusReleasing, StartDate: "2026-10-01"},
		},
	}
	node, airing := latestAiringByFormat(record, func(node WatchOrderNode) bool {
		return isSeriesSeasonFormat(node.Format)
	})
	require.True(t, airing)
	require.Equal(t, uint64(201), node.ID,
		"the unnumbered newest season reads as season 0 without a pin")

	record.Overrides = map[string]map[watchOrderOverrideField]string{"202": {watchOrderOverrideFieldSeason: "3"}}
	node, airing = latestAiringByFormat(record, func(node WatchOrderNode) bool {
		return isSeriesSeasonFormat(node.Format)
	})
	require.True(t, airing)
	require.Equal(t, uint64(202), node.ID, "the pinned season is the one still airing")
}
