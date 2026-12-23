package watchlist

import (
	"testing"

	"github.com/actions-bot-builder/dotfiles/watchlistd/anilist"
	"github.com/stretchr/testify/require"
)

func missingEarlierByID(t *testing.T, record WatchOrderRecord) map[int64][]string {
	t.Helper()
	view := apiWatchOrderView(record)
	missing := make(map[int64][]string, len(*view.Items))
	for _, entry := range *view.Items {
		values := []string{}
		if entry.MissingEarlier != nil {
			values = *entry.MissingEarlier
		}
		missing[entry.Id] = values
	}
	return missing
}

func TestReadingSourcesAreNotPredecessorsOfTheAnime(t *testing.T) {
	record := WatchOrderRecord{
		AniListID: 142074, WatchlistID: "tt16255458", Title: "Example Series H",
		Items: []WatchOrderStoredEntry{
			{ID: 104504, TitleEnglish: "Example Series H",
				Format: anilist.MediaFormatNovel, Section: WatchOrderSectionReading, StartDate: "2018-05-30"},
			{ID: 104503, TitleEnglish: "Example Series H: The World of Otome Games is Tough for Mobs",
				Format: anilist.MediaFormatManga, Section: WatchOrderSectionAlternative, StartDate: "2018-10-09"},
			{ID: 142074, TitleEnglish: "Example Series H",
				Format: anilist.MediaFormatTv, Section: WatchOrderSectionMain, StartDate: "2022-04-03"},
			{ID: 159309, TitleEnglish: "Example Series H Season 2",
				Format: anilist.MediaFormatTv, Section: WatchOrderSectionMain, StartDate: "2026-07-08"},
		},
	}
	missing := missingEarlierByID(t, record)
	require.Empty(t, missing[104504], "a novel row has no predecessors")
	require.Empty(t, missing[104503], "a manga row has no predecessors")
	require.Empty(t, missing[142074], "the first season has nothing before it")
	require.Equal(t, []string{
		"Example Series H",
	}, missing[159309], "only the 2022 TV season predates the 2026 season")
}

func TestMainSectionReadingSourceIsNotAPredecessor(t *testing.T) {
	record := WatchOrderRecord{
		AniListID: 30, WatchlistID: "tt993401", Title: "Reading Side",
		Items: []WatchOrderStoredEntry{
			{ID: 30, TitleEnglish: "Reading Side", Format: anilist.MediaFormatTv, Section: WatchOrderSectionMain,
				StartDate: "2020-01-01"},
			{ID: 31, TitleEnglish: "Reading Side: The Manga", Format: anilist.MediaFormatManga,
				Section: WatchOrderSectionMain, StartDate: "2021-06-01"},
		},
	}
	missing := missingEarlierByID(t, record)
	require.Empty(t, missing[30])
	require.Empty(t, missing[31], "a main-section manga row still has no predecessors")
}

func TestVideoSideStoryIsAnExtraNotAPredecessor(t *testing.T) {
	record := WatchOrderRecord{
		AniListID: 40, WatchlistID: "tt993402", Title: "Side Story Show",
		Items: []WatchOrderStoredEntry{
			{ID: 40, TitleEnglish: "Side Story Show", Format: anilist.MediaFormatTv, Section: WatchOrderSectionMain,
				StartDate: "2020-01-01"},
			{ID: 41, TitleEnglish: "Side Story Show OVA", Format: anilist.MediaFormatOva,
				Section: WatchOrderSectionSideStory, StartDate: "2021-01-01"},
			{ID: 42, TitleEnglish: "Side Story Show Season 2", Format: anilist.MediaFormatTv,
				Section: WatchOrderSectionMain, StartDate: "2022-01-01"},
		},
	}
	missing := missingEarlierByID(t, record)
	require.Equal(t, []string{"Side Story Show"}, missing[42])
	require.NotContains(t, missing[42], "Side Story Show OVA")
}

func TestMissingEarlierSkipsRowsAnchoredToTheTarget(t *testing.T) {
	record := WatchOrderRecord{
		AniListID: 50, WatchlistID: "tt993403", Title: "Anchor Show",
		Items: []WatchOrderStoredEntry{
			{ID: 50, TitleEnglish: "Anchor Show", Format: anilist.MediaFormatTv, Section: WatchOrderSectionMain,
				StartDate: "2020-01-01"},
			{ID: 51, TitleEnglish: "Anchor Show Special", Format: anilist.MediaFormatSpecial,
				Section: WatchOrderSectionSideStory, AnchorID: 52, StartDate: "2019-01-01"},
			{ID: 52, TitleEnglish: "Anchor Show Season 2", Format: anilist.MediaFormatTv,
				Section: WatchOrderSectionMain, StartDate: "2022-01-01"},
		},
	}
	missing := missingEarlierByID(t, record)
	require.Equal(t, []string{"Anchor Show"}, missing[52],
		"the special anchored to the target belongs to it, not to its predecessors")
}
