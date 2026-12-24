package watchlist

import (
	"testing"
	"time"

	"github.com/actions-bot-builder/dotfiles/watchlistd/anilist"
	watchorder "github.com/actions-bot-builder/dotfiles/watchlistd/watchorder"
	"github.com/stretchr/testify/require"
)

func seasonOverrideTestRecord() watchorder.WatchOrderRecord {
	return watchorder.WatchOrderRecord{
		AniListID:   101,
		WatchlistID: "tt_season_override",
		Title:       "Override Show",
		Items: []watchorder.WatchOrderStoredEntry{
			{ID: 101, TitleEnglish: "Override Show", Format: anilist.MediaFormatTv, Section: watchorder.WatchOrderSectionMain,
				Status: anilist.MediaStatusReleasing, StartDate: "2020-01-01"},
			{ID: 102, TitleEnglish: "Override Show: The Next Chapter", Format: anilist.MediaFormatTv,
				Section: watchorder.WatchOrderSectionMain, Status: anilist.MediaStatusReleasing, StartDate: "2020-09-01"},
			{ID: 103, TitleEnglish: "Override Show Season 3", Format: anilist.MediaFormatTv,
				Section: watchorder.WatchOrderSectionMain, Status: anilist.MediaStatusFinished, StartDate: "2022-01-01"},
		},
	}
}

func TestSeasonOverrideWinsOverTitleHeuristics(t *testing.T) {
	record := seasonOverrideTestRecord()
	require.Equal(t, 1, watchorder.BuildWatchOrderSeasons(record).NumberByEntry[102],
		"without a pin the sequel is read as part of season 1")

	record.Overrides = map[string]map[watchorder.WatchOrderOverrideField]string{"102": {watchorder.WatchOrderOverrideFieldSeason: "2"}}
	seasons := watchorder.BuildWatchOrderSeasons(record)
	require.Equal(t, 1, seasons.NumberByEntry[101])
	require.Equal(t, 2, seasons.NumberByEntry[102])
	require.Equal(t, 3, seasons.NumberByEntry[103])
	require.Equal(t, 3, seasons.Count)

	merged, _ := watchorder.MergeWatchOrderTimeline(timelineFromWatchOrder(record), record, time.Time{})
	require.Equal(t, "2", merged.Overrides["102"][watchorder.WatchOrderOverrideFieldSeason])
	require.Equal(t, 2, watchorder.BuildWatchOrderSeasons(merged).NumberByEntry[102])
}

func TestSeasonOverrideCanExcludeARow(t *testing.T) {
	record := seasonOverrideTestRecord()
	record.Overrides = map[string]map[watchorder.WatchOrderOverrideField]string{"102": {watchorder.WatchOrderOverrideFieldSeason: "0"}}
	seasons := watchorder.BuildWatchOrderSeasons(record)
	require.NotContains(t, seasons.NumberByEntry, uint64(102))
	require.Equal(t, 1, seasons.NumberByEntry[101])
	require.Equal(t, 3, seasons.NumberByEntry[103])
}

func TestSeasonOverrideOutsideProgressRangeIsIgnored(t *testing.T) {
	record := seasonOverrideTestRecord()
	record.Overrides = map[string]map[watchorder.WatchOrderOverrideField]string{"102": {watchorder.WatchOrderOverrideFieldSeason: "4294967296"}}
	season, pinned := watchorder.WatchOrderSeasonOverride(record, record.Items[1])
	require.False(t, pinned)
	require.Zero(t, season)
}

func TestLatestAiringUsesSeasonOverride(t *testing.T) {
	record := watchorder.WatchOrderRecord{
		AniListID:   201,
		WatchlistID: "tt_airing_override",
		Title:       "Airing Override",
		Items: []watchorder.WatchOrderStoredEntry{
			{ID: 201, TitleEnglish: "Airing Override Season 2", Format: anilist.MediaFormatTv,
				Section: watchorder.WatchOrderSectionMain, Status: anilist.MediaStatusReleasing, StartDate: "2024-01-01"},
			{ID: 202, TitleEnglish: "Airing Override", Format: anilist.MediaFormatTv,
				Section: watchorder.WatchOrderSectionMain, Status: anilist.MediaStatusReleasing, StartDate: "2026-10-01"},
		},
	}
	node, airing := watchorder.LatestAiringByFormat(record, func(node watchorder.WatchOrderNode) bool {
		return watchorder.IsSeriesSeasonFormat(node.Format)
	})
	require.True(t, airing)
	require.Equal(t, uint64(201), node.ID,
		"the unnumbered newest season reads as season 0 without a pin")

	record.Overrides = map[string]map[watchorder.WatchOrderOverrideField]string{"202": {watchorder.WatchOrderOverrideFieldSeason: "3"}}
	node, airing = watchorder.LatestAiringByFormat(record, func(node watchorder.WatchOrderNode) bool {
		return watchorder.IsSeriesSeasonFormat(node.Format)
	})
	require.True(t, airing)
	require.Equal(t, uint64(202), node.ID, "the pinned season is the one still airing")
}
