package watchlist

import (
	"strings"
	"testing"
	"time"

	"github.com/actions-bot-builder/dotfiles/watchlistd/anilist"
	app "github.com/actions-bot-builder/dotfiles/watchlistd/app"
	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	storage "github.com/actions-bot-builder/dotfiles/watchlistd/storage"
	watchorder "github.com/actions-bot-builder/dotfiles/watchlistd/watchorder"
	"github.com/samber/lo"
	"github.com/stretchr/testify/require"
)

func TestUpcomingFranchiseMovieAppearsOnCalendarWhileViewerIsBehind(t *testing.T) {
	newCalendarStorage(t)
	releaseDate := time.Now().UTC().AddDate(0, 0, 45).Format(time.DateOnly)
	record := watchorder.WatchOrderRecord{Items: []watchorder.WatchOrderStoredEntry{
		watchorder.EntryFromNode(watchorder.WatchOrderNode{
			ID: 86635, TitleEnglish: "Example Series K",
			Format: anilist.MediaFormatManga, StartDate: "2015-05-19",
		}, watchorder.WatchOrderSectionReading, 0, false, ""),
		watchorder.EntryFromNode(watchorder.WatchOrderNode{
			ID: 101921, TitleEnglish: "Example Series K",
			Format: anilist.MediaFormatTv, Status: anilist.MediaStatusFinished, StartDate: "2019-01-12",
		}, watchorder.WatchOrderSectionMain, 0, false, ""),
		watchorder.EntryFromNode(watchorder.WatchOrderNode{
			ID: 112641, TitleEnglish: "Example Series K?",
			Format: anilist.MediaFormatTv, Status: anilist.MediaStatusFinished, StartDate: "2020-04-11",
		}, watchorder.WatchOrderSectionMain, 0, false, ""),
		watchorder.EntryFromNode(watchorder.WatchOrderNode{
			ID: 125368, TitleRomaji: "Example Series K Special",
			Format: anilist.MediaFormatOva, Status: anilist.MediaStatusFinished, StartDate: "2021-05-19",
		}, watchorder.WatchOrderSectionSideStory, 112641, false, ""),
		watchorder.EntryFromNode(watchorder.WatchOrderNode{
			ID: 205081, TitleRomaji: "Example Series K: The Movie",
			Format: anilist.MediaFormatMovie, Status: anilist.MediaStatusNotYetReleased, StartDate: releaseDate,
		}, watchorder.WatchOrderSectionMain, 0, false, ""),
	}}
	item := core.MediaItem{
		ID: "tt9000005", Type: core.MediaTypeTV, Title: "Example Series K Special",
		Progress: ptr(uint32(1)), TotalUnits: ptr(uint32(3)),
	}

	require.True(t, watchorder.ArmUpcomingRelease(&item, record, time.Now().UTC().Format(time.DateOnly)))
	require.Equal(t, releaseDate, *item.NextReleaseDate)
	require.NotNil(t, item.NextReleaseUnit)
	require.Zero(t, *item.NextReleaseUnit, "a movie must not be labeled as a new season")

	calendar := generateCalendar(t, item)
	require.Contains(t, calendar, "DTSTART;VALUE=DATE:"+strings.ReplaceAll(releaseDate, "-", ""))
	require.Contains(t, calendar, "SUMMARY:🎬 Example Series K Sp…\r\n")
	require.NotContains(t, calendar, "S04")
}

func TestBuildWatchOrderSeasonsNumbersRomanSequel(t *testing.T) {
	record := watchorder.WatchOrderRecord{AniListID: 1, Title: "Example Series O", Items: []watchorder.WatchOrderStoredEntry{
		{ID: 1, TitleEnglish: "Example Series O", Format: anilist.MediaFormatTv, Status: anilist.MediaStatusFinished, StartDate: "2015-07-07", Section: watchorder.WatchOrderSectionMain},
		{ID: 2, TitleEnglish: "Example Series O II", Format: anilist.MediaFormatTv, Status: anilist.MediaStatusFinished, StartDate: "2018-01-09", Section: watchorder.WatchOrderSectionMain},
		{ID: 3, TitleEnglish: "Example Series O III", Format: anilist.MediaFormatTv, Status: anilist.MediaStatusFinished, StartDate: "2018-07-10", Section: watchorder.WatchOrderSectionMain},
		{ID: 4, TitleEnglish: "Example Series O IV", Format: anilist.MediaFormatTv, Status: anilist.MediaStatusFinished, StartDate: "2022-07-05", Section: watchorder.WatchOrderSectionMain},
	}}
	seasons := watchorder.BuildWatchOrderSeasons(record)
	require.Equal(t, 4, seasons.Count)
	require.Equal(t, 1, seasons.NumberByEntry[1])
	require.Equal(t, 2, seasons.NumberByEntry[2])
	require.Equal(t, 3, seasons.NumberByEntry[3])
	require.Equal(t, 4, seasons.NumberByEntry[4])
	require.Equal(t, "2022-07-05", seasons.StartBySeason[4])
}

func TestSubscribeSequelWithoutAirDatesIsItsOwnSeason(t *testing.T) {
	record := watchorder.WatchOrderRecord{AniListID: 1, Title: "Example Series M", Items: []watchorder.WatchOrderStoredEntry{
		{ID: 1, TitleEnglish: "Example Series M", Format: anilist.MediaFormatTv, Status: anilist.MediaStatusFinished, StartDate: "2017-07-07", Section: watchorder.WatchOrderSectionMain},
		// No start date: only the titles can tell this row apart.
		{
			ID: 2, TitleEnglish: "Example Series M: Golden City",
			Format: anilist.MediaFormatTv, Status: anilist.MediaStatusFinished, Section: watchorder.WatchOrderSectionMain,
		},
	}}
	seasons := watchorder.BuildWatchOrderSeasons(record)
	require.Equal(t, 2, seasons.Count, "a colon subtitle is a new season, not a second cour")
	require.Equal(t, 1, seasons.NumberByEntry[1])
	require.Equal(t, 2, seasons.NumberByEntry[2])
}

func TestSplitCourSubtitleWithAirDatesStaysOneSeason(t *testing.T) {
	record := watchorder.WatchOrderRecord{AniListID: 1, Title: "Example Series S Part 3", Items: []watchorder.WatchOrderStoredEntry{
		{
			ID: 1, TitleEnglish: "Example Series S Part 3", Format: anilist.MediaFormatTv,
			Status: anilist.MediaStatusFinished, StartDate: "2014-04-05", Section: watchorder.WatchOrderSectionMain,
		},
		{
			ID: 2, TitleEnglish: "Example Series S Part 3: Battle in Egypt",
			Format: anilist.MediaFormatTv, Status: anilist.MediaStatusFinished, StartDate: "2015-01-10", Section: watchorder.WatchOrderSectionMain,
		},
	}}
	seasons := watchorder.BuildWatchOrderSeasons(record)
	require.Equal(t, 1, seasons.Count)
	require.Equal(t, 1, seasons.NumberByEntry[1])
	require.Equal(t, 1, seasons.NumberByEntry[2])
}

func TestArmUpcomingReleaseTracksUnstartedShow(t *testing.T) {
	record := watchorder.WatchOrderRecord{AniListID: 1, Title: "New Show", Items: []watchorder.WatchOrderStoredEntry{
		{ID: 1, TitleEnglish: "New Show", Format: anilist.MediaFormatTv, Status: anilist.MediaStatusFinished, StartDate: "2020-01-01", Section: watchorder.WatchOrderSectionMain},
		{ID: 2, TitleEnglish: "New Show Season 2", Format: anilist.MediaFormatTv, Status: anilist.MediaStatusNotYetReleased, StartDate: "2027-01-15", Section: watchorder.WatchOrderSectionMain},
	}}
	today := "2026-11-12"

	untracked := core.MediaItem{ID: "tt1000031", Title: "New Show", Type: core.MediaTypeTV, TotalUnits: ptr(uint32(1))}
	require.False(t, watchorder.ArmUpcomingRelease(&untracked, record, today))
	require.Nil(t, untracked.NextReleaseDate, "an untracked, unstarted show stays off the calendar")

	tracked := core.MediaItem{
		ID: "tt1000032", Title: "New Show", Type: core.MediaTypeTV,
		TotalUnits: ptr(uint32(1)), TrackNextSeason: ptr(true),
	}
	require.True(t, watchorder.ArmUpcomingRelease(&tracked, record, today))
	require.Equal(t, "2027-01-15", lo.FromPtr(tracked.NextReleaseDate))
	require.Equal(t, uint32(2), lo.FromPtr(tracked.NextReleaseUnit))
	require.True(t, core.WantsNextSeason(&tracked))

	aired := record
	aired.Items[1].Status = anilist.MediaStatusReleasing
	aired.Items[1].StartDate = "2027-01-15"
	require.True(t, watchorder.ApplyTrackedSeasonPremiere(&tracked, aired, "2027-01-20"))
	require.Equal(t, uint32(2), lo.FromPtr(tracked.PremiereStartedSeason))
	require.Nil(t, tracked.NextReleaseDate)
}

func TestSplitCourContinuationKeepsItsPinnedPremiere(t *testing.T) {
	baseDir := t.TempDir()
	store := setupEventStoreTest(t)
	useTestStorageWithStore(t, baseDir, store)
	t.Cleanup(func() { storage.SetStorageConfig(nil) })

	seasonRow := func(id uint64, title, start string) watchorder.WatchOrderStoredEntry {
		return watchorder.EntryFromNode(watchorder.WatchOrderNode{
			ID: id, TitleEnglish: title, Format: anilist.MediaFormatTv,
			Status: anilist.MediaStatusFinished, StartDate: start,
		}, watchorder.WatchOrderSectionMain, 0, false, "")
	}
	record := watchorder.WatchOrderRecord{
		AniListID: 1, WatchlistID: "tt_split", Title: "Split Show",
		Items: []watchorder.WatchOrderStoredEntry{
			seasonRow(1, "Split Show", "2015-01-01"),
			seasonRow(2, "Split Show Season 2", "2016-01-01"),
			seasonRow(3, "Split Show Season 2 Part 2", "2016-07-01"),
		},
	}
	seasons := watchorder.BuildWatchOrderSeasons(record)
	require.Equal(t, 2, seasons.Count, "the second batch is still season 2")
	require.Equal(t, 3, seasons.AiredUnits(), "but it is a unit of its own for the viewer")
	require.Equal(t, "2016-07-01", seasons.Continuation[2])

	// The state applyTrackedSeasonPremiere leaves behind once the batch airs.
	item := core.MediaItem{
		ID: "tt_split", Type: core.MediaTypeTV, Title: "Split Show",
		Progress: ptr(uint32(2)), TotalUnits: ptr(uint32(3)),
		PremiereStartedSeason: ptr(uint32(3)), PremiereStartedDate: ptr("2016-07-01"),
	}
	require.False(t, watchorder.ReconcilePremiereState(&item, seasons),
		"the continuation pin must survive the next pass")
	require.Equal(t, uint32(3), *item.PremiereStartedSeason)
	require.False(t, watchorder.ApplyFranchiseSeasonCount(&item, seasons),
		"the continuation unit must not be rolled back")
	require.Equal(t, uint32(3), *item.TotalUnits)

	storage.SaveItem(item)
	require.NoError(t, app.SaveWatchOrderRecord(baseDir, record))
	issues, err := watchorder.WatchOrderSeasonCountIssues(baseDir)
	require.NoError(t, err)
	require.Empty(t, issues, "a continuation unit is not an unaired season")

	// Without that second batch the same state is a phantom: the pin is one past
	// a season whose own start date it carries, and the count has no season to
	// back it. Both must still be repaired.
	plainSeasons := watchorder.BuildWatchOrderSeasons(watchorder.WatchOrderRecord{
		AniListID: 1, WatchlistID: "tt_split", Title: "Split Show",
		Items: []watchorder.WatchOrderStoredEntry{
			seasonRow(1, "Split Show", "2015-01-01"),
			seasonRow(2, "Split Show Season 2", "2016-01-01"),
		},
	})
	require.Equal(t, 2, plainSeasons.AiredUnits())
	phantom := item
	require.True(t, watchorder.ApplyFranchiseSeasonCount(&phantom, plainSeasons))
	require.Equal(t, uint32(2), *phantom.TotalUnits)
	phantomPremiere := item
	phantomPremiere.PremiereStartedDate = ptr("2016-01-01")
	require.True(t, watchorder.ReconcilePremiereState(&phantomPremiere, plainSeasons))
	require.Nil(t, phantomPremiere.PremiereStartedSeason)
}

func TestUpcomingBatchAndNextSeasonGetTheirPremiere(t *testing.T) {
	seriesRow := func(id uint64, title string, status anilist.MediaStatus, start string) watchorder.WatchOrderStoredEntry {
		return watchorder.EntryFromNode(watchorder.WatchOrderNode{
			ID: id, TitleEnglish: title, Format: anilist.MediaFormatTv,
			Status: status, StartDate: start,
		}, watchorder.WatchOrderSectionMain, 0, false, "")
	}
	for _, test := range []struct {
		name      string
		target    uint64
		rows      []watchorder.WatchOrderStoredEntry
		continues bool
	}{
		{
			name:      "split cour: Example Series C Season 3 Part 2",
			target:    217434,
			continues: true,
			rows: []watchorder.WatchOrderStoredEntry{
				seriesRow(39535, "Example Series C Season 1", anilist.MediaStatusFinished, "2021-01-11"),
				seriesRow(155088, "Example Series C Season 2", anilist.MediaStatusFinished, "2023-07-03"),
				seriesRow(200310, "Example Series C Season 3", anilist.MediaStatusFinished, "2026-07-01"),
				seriesRow(217434, "Example Series C Season 3 Part 2", anilist.MediaStatusNotYetReleased, "2027-01-01"),
			},
		},
		{
			name:   "next season: Example Series N 4",
			target: 187924,
			rows: []watchorder.WatchOrderStoredEntry{
				seriesRow(21255, "Example Series D Season 1", anilist.MediaStatusFinished, "2016-01-14"),
				seriesRow(21699, "Example Series D Season 2", anilist.MediaStatusFinished, "2017-01-12"),
				seriesRow(136550, "Example Series D Season 3", anilist.MediaStatusFinished, "2024-04-10"),
				seriesRow(187924, "Example Series D Season 4", anilist.MediaStatusNotYetReleased, "2027-01-01"),
			},
		},
	} {
		t.Run(test.name, func(t *testing.T) {
			record := watchorder.WatchOrderRecord{
				AniListID: 1, WatchlistID: "tt_premiere",
				Title: "Premiere Show", Items: test.rows,
			}
			item := core.MediaItem{
				ID: "tt_premiere", Type: core.MediaTypeTV, Title: "Premiere Show",
				Progress: ptr(uint32(3)), TotalUnits: ptr(uint32(3)),
				TrackNextSeason: ptr(true),
			}

			require.True(t, watchorder.ArmUpcomingRelease(&item, record, "2026-11-12"))
			require.Equal(t, "2027-01-01", lo.FromPtr(item.NextReleaseDate))
			require.Equal(t, uint32(4), lo.FromPtr(item.NextReleaseUnit))
			require.False(t, watchorder.ApplyTrackedSeasonPremiere(&item, record, "2026-12-01"))

			aired := record
			for i := range aired.Items {
				if uint64(aired.Items[i].ID) == test.target {
					aired.Items[i].Status = anilist.MediaStatusReleasing
				}
			}
			require.True(t, watchorder.ApplyTrackedSeasonPremiere(&item, aired, "2027-02-01"))
			require.Equal(t, uint32(4), lo.FromPtr(item.PremiereStartedSeason))
			require.Equal(t, "2027-01-01", lo.FromPtr(item.PremiereStartedDate))
			require.Equal(t, uint32(4), lo.FromPtr(item.TotalUnits))
			require.Nil(t, item.NextReleaseDate)
			require.Nil(t, item.NextReleaseUnit)
			require.Equal(t, string(core.MediaStatusAiring), lo.FromPtr(item.Status))
			require.True(t, core.WantsNextSeason(&item))

			seasons := watchorder.BuildWatchOrderSeasonsForDate(aired, "2027-02-01")
			require.Equal(t, 4, seasons.AiredUnits())
			require.False(t, watchorder.ReconcilePremiereState(&item, seasons),
				"the premiere pin must survive the next pass")
			require.False(t, watchorder.ApplyFranchiseSeasonCount(&item, seasons),
				"the count must not roll back on the next pass")
			require.Equal(t, uint32(4), lo.FromPtr(item.TotalUnits))
			if test.continues {
				require.Equal(t, "2027-01-01", seasons.Continuation[3],
					"the second batch is the continuation of season 3")
			} else {
				require.Empty(t, seasons.Continuation)
			}

			announced := watchorder.BuildWatchOrderSeasonsForDate(record, "2026-11-12")
			require.Equal(t, 3, announced.AiredUnits())
		})
	}
}
