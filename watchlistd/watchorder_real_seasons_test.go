package watchlist

import (
	"testing"
	"time"

	"github.com/actions-bot-builder/dotfiles/watchlistd/anilist"
	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	watchorder "github.com/actions-bot-builder/dotfiles/watchlistd/watchorder"
	"github.com/samber/lo"
	"github.com/stretchr/testify/require"
)

// timelineFromWatchOrder rebuilds the timeline a refresh would receive from the
// stored rows. Merging it back is the no-network version of a watch order check.
func timelineFromWatchOrder(record watchorder.WatchOrderRecord) watchorder.AnimeWatchOrderTimeline {
	timeline := watchorder.AnimeWatchOrderTimeline{SideStoryAnchorByID: make(map[uint64]uint64)}
	for _, entry := range record.Items {
		node := entry.ToNode()
		switch entry.Section {
		case watchorder.WatchOrderSectionMain:
			timeline.MainStoryline = append(timeline.MainStoryline, node)
		case watchorder.WatchOrderSectionSideStory:
			timeline.SideStories = append(timeline.SideStories, node)
			if entry.AnchorID > 0 {
				timeline.SideStoryAnchorByID[node.ID] = uint64(entry.AnchorID)
			}
		case watchorder.WatchOrderSectionAlternative:
			timeline.Alternatives = append(timeline.Alternatives, node)
		case watchorder.WatchOrderSectionSummary:
			timeline.Summaries = append(timeline.Summaries, node)
		case watchorder.WatchOrderSectionReading:
			timeline.ReadingSources = append(timeline.ReadingSources, node)
		}
		if uint64(entry.ID) == uint64(record.AniListID) {
			timeline.Selected = node
		}
	}
	if timeline.Selected.ID == 0 && len(timeline.MainStoryline) > 0 {
		timeline.Selected = timeline.MainStoryline[0]
	}
	return timeline
}

func withoutWatchOrderEntries(record watchorder.WatchOrderRecord, ids ...uint64) watchorder.WatchOrderRecord {
	drop := make(map[uint64]bool, len(ids))
	for _, id := range ids {
		drop[id] = true
	}
	filtered := record
	filtered.Items = nil
	for _, entry := range record.Items {
		if drop[uint64(entry.ID)] {
			continue
		}
		entry.IsNew = false
		filtered.Items = append(filtered.Items, entry)
	}
	return filtered
}

func indexOfWatchOrderEntry(t *testing.T, record watchorder.WatchOrderRecord, id uint64) int {
	t.Helper()
	for i, entry := range record.Items {
		if uint64(entry.ID) == id {
			return i
		}
	}
	require.FailNowf(t, "missing entry", "record %q has no AniList id %d", record.Title, id)
	return -1
}

func watchOrderEntry(t *testing.T, record watchorder.WatchOrderRecord, id uint64) watchorder.WatchOrderStoredEntry {
	t.Helper()
	for _, entry := range record.Items {
		if uint64(entry.ID) == id {
			return entry
		}
	}
	require.FailNowf(t, "missing entry", "record %q has no AniList id %d", record.Title, id)
	return watchorder.WatchOrderStoredEntry{}
}

func syntheticLayoutEntry(id uint64, title, format, section, startDate string, anchorID uint64) watchorder.WatchOrderStoredEntry {
	return watchorder.WatchOrderStoredEntry{
		ID: watchorder.FlexUint64(id), TitleEnglish: title, TitleRomaji: title,
		Format: anilist.MediaFormat(format), Status: anilist.MediaStatusFinished,
		Section: watchorder.WatchOrderSection(section), StartDate: startDate, AnchorID: watchorder.FlexUint64(anchorID),
	}
}

func syntheticSplitCourRecord() watchorder.WatchOrderRecord {
	sixthPartTwo := syntheticLayoutEntry(210482, "Example Franchise 6th Stage Part 2", "TV", "main", "2026-09-25", 0)
	sixthPartTwo.Status = anilist.MediaStatusReleasing
	return watchorder.WatchOrderRecord{
		AniListID: 14719, WatchlistID: "test:franchise", Title: "Example Franchise",
		Items: []watchorder.WatchOrderStoredEntry{
			syntheticLayoutEntry(14719, "Example Franchise 1st Stage", "TV", "main", "2017-01-01", 0),
			syntheticLayoutEntry(20474, "Example Franchise 2nd Stage", "TV", "main", "2018-01-01", 0),
			syntheticLayoutEntry(20799, "Example Franchise 2nd Stage Part 2", "TV", "main", "2018-06-01", 0),
			syntheticLayoutEntry(21450, "Example Franchise 3rd Stage", "TV", "main", "2019-01-01", 0),
			syntheticLayoutEntry(102883, "Example Franchise 4th Stage", "TV", "main", "2020-01-01", 0),
			syntheticLayoutEntry(131942, "Example Franchise 5th Stage", "TV", "main", "2022-01-01", 0),
			syntheticLayoutEntry(146722, "Example Franchise 5th Stage Part 2", "TV", "main", "2022-09-01", 0),
			syntheticLayoutEntry(190327, "Example Franchise 6th Stage", "TV", "main", "2026-04-01", 0),
			sixthPartTwo,
			syntheticLayoutEntry(21778, "Example Special", "OVA", "side", "2021-02-01", 14719),
		},
	}
}

func syntheticOVARecord() watchorder.WatchOrderRecord {
	return watchorder.WatchOrderRecord{
		AniListID: 3455, WatchlistID: "test:series-a", Title: "Example Series",
		Items: []watchorder.WatchOrderStoredEntry{
			syntheticLayoutEntry(3455, "Example Series Season 1", "TV", "main", "2010-01-01", 0),
			syntheticLayoutEntry(9181, "Example Series Season 2", "TV", "main", "2011-01-01", 0),
			syntheticLayoutEntry(13663, "Example Series Season 3", "TV", "main", "2012-01-01", 0),
			syntheticLayoutEntry(20995, "Example Series Season 4", "TV", "main", "2014-01-01", 0),
			syntheticLayoutEntry(5667, "Example Series OVA One", "OVA", "main", "2011-04-01", 0),
			syntheticLayoutEntry(21853, "Example Series OVA Two", "OVA", "main", "2016-01-04", 0),
			syntheticLayoutEntry(100659, "Example Series OVA Three", "OVA", "main", "2017-01-04", 0),
			syntheticLayoutEntry(121848, "Example Series OVA Four", "OVA", "alternative", "2017-02-01", 0),
			syntheticLayoutEntry(90001, "Example Source", "MANGA", "reading", "2010-01-01", 0),
		},
	}
}

func TestProviderLayoutGroupsSplitCours(t *testing.T) {
	record := syntheticSplitCourRecord()
	seasons := watchorder.BuildWatchOrderSeasons(record)
	require.Equal(t, 6, seasons.Count)

	expected := map[uint64]int{
		14719:  1,
		20474:  2,
		20799:  2, // Battle in Egypt is the second cour of Example Series S Part 3
		21450:  3,
		102883: 4,
		131942: 5,
		146722: 5, // the second cour shares season 5
		190327: 6,
		210482: 6, // 2nd-3rd STAGE continues 1st STAGE
	}
	for id, want := range expected {
		require.Equal(t, want, seasons.NumberByEntry[id], "AniList entry %d", id)
	}
	require.NotContains(t, seasons.NumberByEntry, uint64(21778),
		"a side-story OVA is not a mainline season")

	// A stale pinned season outside the synthetic layout is cleared.
	item := core.MediaItem{
		ID:                    "test:franchise",
		Title:                 "Example Franchise",
		Type:                  core.MediaTypeTV,
		Progress:              ptr(uint32(5)),
		TotalUnits:            ptr(uint32(3)),
		PremiereStartedSeason: ptr(uint32(3)),
		PremiereStartedDate:   ptr("2012-10-06"),
	}
	require.True(t, watchorder.ApplyFranchiseSeasonCount(&item, seasons))
	require.Equal(t, uint32(6), *item.TotalUnits,
		"the season picker counts the six aired seasons")
	require.True(t, watchorder.ReconcilePremiereState(&item, seasons))
	require.Nil(t, item.PremiereStartedSeason)
	require.Nil(t, item.PremiereStartedDate)
}

func TestPremierePinFromASplitCourSurvivesRepair(t *testing.T) {
	record := syntheticSplitCourRecord()
	seasons := watchorder.BuildWatchOrderSeasons(record)
	item := core.MediaItem{ID: "test:franchise", Title: "Example Franchise",
		Type: core.MediaTypeTV, Progress: ptr(uint32(5)), TotalUnits: ptr(uint32(6)),
		PremiereStartedSeason: ptr(uint32(5)),
		PremiereStartedDate:   new("2022-09-01")}
	require.Contains(t, seasons.StartsBySeason[5], "2022-09-01")
	require.False(t, watchorder.ReconcilePremiereState(&item, seasons))
	require.NotNil(t, item.PremiereStartedSeason)
	require.Equal(t, "2022-09-01", *item.PremiereStartedDate)
}

func TestMergeOnlyFlagsReleasesAfterTheWatchedMark(t *testing.T) {
	full := syntheticSplitCourRecord()
	timeline := timelineFromWatchOrder(full)

	marked := time.Date(2026, 10, 5, 0, 0, 0, 0, time.UTC)
	merged, added := watchorder.MergeWatchOrderTimeline(timeline, full, marked)
	require.Empty(t, added, "nothing about this record is new after the mark")
	for _, entry := range merged.Items {
		require.Falsef(t, entry.IsNew, "entry %d must not stay NEW", uint64(entry.ID))
	}

	prior := withoutWatchOrderEntries(full, 190327, 210482)
	prior, _ = watchorder.MergeWatchOrderTimeline(timelineFromWatchOrder(prior), prior, time.Time{})
	_, added = watchorder.MergeWatchOrderTimeline(timeline, prior,
		time.Date(2026, 2, 1, 0, 0, 0, 0, time.UTC))
	require.Len(t, added, 2)
	for _, entry := range added {
		require.Truef(t, entry.IsNew, "entry %d released after the mark", uint64(entry.ID))
	}

	missingFirst := withoutWatchOrderEntries(full, 14719)
	missingFirst, _ = watchorder.MergeWatchOrderTimeline(timelineFromWatchOrder(missingFirst), missingFirst, time.Time{})
	_, added = watchorder.MergeWatchOrderTimeline(timeline, missingFirst, marked)
	require.Empty(t, added, "an old prequel is not a new release")
}

func TestOVAsAreNotSeasonsOrNew(t *testing.T) {
	record := syntheticOVARecord()
	seasons := watchorder.BuildWatchOrderSeasons(record)
	require.Equal(t, 4, seasons.Count)
	require.Equal(t, 1, seasons.NumberByEntry[3455])
	require.Equal(t, 2, seasons.NumberByEntry[9181])
	require.Equal(t, 3, seasons.NumberByEntry[13663])
	require.Equal(t, 4, seasons.NumberByEntry[20995])
	require.NotContains(t, seasons.NumberByEntry, uint64(5667), "an OVA is not a season")
	require.NotContains(t, seasons.NumberByEntry, uint64(21853), "an OVA is not a season")
	require.NotContains(t, seasons.NumberByEntry, uint64(100659), "an OVA is not a season")

	item := core.MediaItem{ID: "test:series-a", Title: "Example Series", Type: core.MediaTypeTV,
		Progress: ptr(uint32(0)), TotalUnits: ptr(uint32(5))}
	require.True(t, watchorder.ApplyFranchiseSeasonCount(&item, seasons))
	require.Equal(t, uint32(4), *item.TotalUnits,
		"the phantom fifth season came from the two OVAs in the main section")

	timeline := timelineFromWatchOrder(record)
	prior := withoutWatchOrderEntries(record, 121848, 21853, 100659)
	prior, _ = watchorder.MergeWatchOrderTimeline(timelineFromWatchOrder(prior), prior, time.Time{})
	merged, added := watchorder.MergeWatchOrderTimeline(timeline, prior,
		time.Date(2026, 10, 28, 0, 0, 0, 0, time.UTC))
	require.Empty(t, added, "the 2016/2017 OVAs are not new after an October 2026 mark")
	for _, id := range []uint64{21853, 100659} {
		entry := merged.Items[indexOfWatchOrderEntry(t, merged, id)]
		require.Falsef(t, entry.IsNew, "OVA %d must not be NEW", id)
	}
	for _, entry := range merged.Items {
		if entry.Section == watchorder.WatchOrderSectionReading {
			require.Falsef(t, entry.IsNew, "reading entry %d must never be NEW", uint64(entry.ID))
		}
	}
}

func TestPhantomOVAPremiereIsCleared(t *testing.T) {
	record := syntheticOVARecord()
	seasons := watchorder.BuildWatchOrderSeasons(record)
	require.Equal(t, 4, seasons.Count)

	item := core.MediaItem{ID: "test:series-a", Title: "Example Series", Type: core.MediaTypeTV,
		TotalUnits:            ptr(uint32(4)),
		PremiereStartedSeason: ptr(uint32(5)),
		PremiereStartedDate:   ptr("2016-01-04")}
	require.True(t, watchorder.ReconcilePremiereState(&item, seasons))
	require.Nil(t, item.PremiereStartedSeason)
	require.Nil(t, item.PremiereStartedDate)

	// A season 5 date the record does not know at all is a provider-first
	// announcement and keeps its alert.
	announced := core.MediaItem{ID: "test:series-a", Title: "Example Series", Type: core.MediaTypeTV,
		TotalUnits:            ptr(uint32(4)),
		PremiereStartedSeason: ptr(uint32(5)),
		PremiereStartedDate:   ptr("2027-01-08")}
	require.False(t, watchorder.ReconcilePremiereState(&announced, seasons))
	require.NotNil(t, announced.PremiereStartedSeason)
}

func TestOVAAdditionCannotRaiseSeasonCount(t *testing.T) {
	record := syntheticOVARecord()
	seasons := watchorder.BuildWatchOrderSeasons(record)
	ova := watchOrderEntry(t, record, 21853)
	item := core.MediaItem{ID: "test:series-a", Type: core.MediaTypeTV,
		Progress: ptr(uint32(4)), TotalUnits: ptr(uint32(4))}

	require.False(t, watchorder.MarkMainShowAsNew(&item, []watchorder.WatchOrderStoredEntry{ova}, seasons, "2026-11-12"))
	require.Equal(t, uint32(4), *item.TotalUnits)
	require.Nil(t, item.PremiereStartedSeason)
	require.Nil(t, item.NextReleaseDate)
}

func TestBackCatalogueAdditionDoesNotRepinAPremiere(t *testing.T) {
	record := syntheticSplitCourRecord()
	seasons := watchorder.BuildWatchOrderSeasons(record)
	stoneOcean := watchOrderEntry(t, record, 131942)
	stoneOcean.IsNew = false

	item := core.MediaItem{ID: "test:franchise", Title: "Example Franchise",
		Type: core.MediaTypeTV, Progress: ptr(uint32(3)), TotalUnits: ptr(uint32(6))}
	require.False(t, watchorder.MarkMainShowAsNew(&item, []watchorder.WatchOrderStoredEntry{stoneOcean}, seasons,
		"2026-11-12"))
	require.Nil(t, item.PremiereStartedSeason)
	require.Nil(t, item.PremiereStartedDate)
}

func TestNewMainSeasonUsesFranchiseSeasonNumber(t *testing.T) {
	full := syntheticSplitCourRecord()
	timeline := timelineFromWatchOrder(full)
	prior := withoutWatchOrderEntries(full, 210482)
	prior, _ = watchorder.MergeWatchOrderTimeline(timelineFromWatchOrder(prior), prior, time.Time{})
	merged, added := watchorder.MergeWatchOrderTimeline(timeline, prior,
		time.Date(2026, 9, 1, 0, 0, 0, 0, time.UTC))
	require.Len(t, added, 1)
	require.Equal(t, uint64(210482), uint64(added[0].ID))
	require.True(t, added[0].IsNew)

	item := core.MediaItem{ID: "test:franchise", Title: "Example Franchise",
		Type: core.MediaTypeTV, Progress: ptr(uint32(5)), TotalUnits: ptr(uint32(6))}
	seasons := watchorder.BuildWatchOrderSeasons(merged)
	require.Equal(t, 6, seasons.NumberByEntry[210482])
	require.True(t, watchorder.MarkMainShowAsNew(&item, added, seasons, "2026-11-12"))
	require.NotNil(t, item.PremiereStartedSeason)
	require.Equal(t, uint32(6), *item.PremiereStartedSeason,
		"the 2nd-3rd STAGE is still season 6, not a phantom seventh season")
	require.Equal(t, "2026-09-25", lo.FromPtr(item.PremiereStartedDate))
	require.Equal(t, uint32(6), *item.TotalUnits)
	require.Equal(t, string(core.MediaStatusAiring), lo.FromPtr(item.Status))

	item.Progress = ptr(uint32(6))
	item.PremiereStartedSeason = nil
	item.PremiereStartedDate = nil
	require.False(t, watchorder.MarkMainShowAsNew(&item, added, seasons, "2026-11-12"))
	require.Nil(t, item.PremiereStartedSeason)
}
