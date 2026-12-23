package watchlist

import (
	"context"
	"net/http"
	"testing"
	"time"

	"github.com/actions-bot-builder/dotfiles/watchlistd/anilist"
	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
	"github.com/stretchr/testify/require"
)

func TestBuildWatchOrderTimelineSeparatesMainlineAndOtherSections(t *testing.T) {
	root := WatchOrderNode{ID: 101, TitleEnglish: "Franchise Season 1", Format: anilist.MediaFormatTv, StartDate: "2018-01-01"}
	s2 := WatchOrderNode{ID: 102, TitleEnglish: "Franchise Season 2", Format: anilist.MediaFormatTv, StartDate: "2020-01-01"}
	movie := WatchOrderNode{ID: 103, TitleEnglish: "Franchise Movie", Format: anilist.MediaFormatMovie, StartDate: "2021-01-01"}
	ova := WatchOrderNode{ID: 104, TitleEnglish: "Franchise OVA", Format: anilist.MediaFormatOva, StartDate: "2019-01-01"}
	manga := WatchOrderNode{ID: 105, TitleEnglish: "Franchise Manga", Format: anilist.MediaFormatManga, StartDate: "2017-01-01"}
	mangaSpinOff := WatchOrderNode{ID: 106, TitleEnglish: "Franchise Spin-Off Manga", Format: anilist.MediaFormatManga, StartDate: "2016-01-01"}
	sourceManga := WatchOrderNode{ID: 107, TitleEnglish: "Franchise Source Novel", Format: anilist.MediaFormatNovel, StartDate: "2015-01-01"}
	characterManga := WatchOrderNode{ID: 108, TitleEnglish: "Unrelated Character Manga", Format: anilist.MediaFormatManga, StartDate: "2014-01-01"}
	parentManga := WatchOrderNode{ID: 109, TitleEnglish: "Unrelated Parent Novel", Format: anilist.MediaFormatNovel, StartDate: "2013-01-01"}
	characterSpecial := WatchOrderNode{ID: 110, TitleEnglish: "Unrelated Promo Special", Format: anilist.MediaFormatSpecial, StartDate: "2012-01-01"}
	childONA := WatchOrderNode{ID: 111, TitleEnglish: "Cross-Franchise ONA", Format: anilist.MediaFormatOna, StartDate: "2011-01-01"}
	otherOVA := WatchOrderNode{ID: 112, TitleEnglish: "Related OVA", Format: anilist.MediaFormatOva, StartDate: "2010-01-01"}
	otherSpecial := WatchOrderNode{ID: 113, TitleEnglish: "Related DVD Special", Format: anilist.MediaFormatSpecial, StartDate: "2009-01-01"}
	otherONA := WatchOrderNode{ID: 114, TitleEnglish: "Unverified Promo ONA", Format: anilist.MediaFormatOna, StartDate: "2008-01-01"}
	sideManga := WatchOrderNode{ID: 115, TitleEnglish: "Related Side Story Manga", Format: anilist.MediaFormatManga, StartDate: "2007-01-01"}

	nodesMap := map[uint64]WatchOrderNode{
		101: root, 102: s2, 103: movie, 104: ova, 105: manga, 106: mangaSpinOff,
		107: sourceManga, 108: characterManga, 109: parentManga,
		110: characterSpecial, 111: childONA, 112: otherOVA, 113: otherSpecial,
		114: otherONA, 115: sideManga,
	}

	relations := []AniListRelation{
		{FromID: 101, RelationType: anilist.MediaRelationSequel, Node: s2},
		{FromID: 102, RelationType: anilist.MediaRelationPrequel, Node: root},
		{FromID: 102, RelationType: anilist.MediaRelationSequel, Node: movie},
		{FromID: 101, RelationType: anilist.MediaRelationSideStory, Node: ova},
		{FromID: 101, RelationType: anilist.MediaRelationAdaptation, Node: manga},
		{FromID: 101, RelationType: anilist.MediaRelationSpinOff, Node: mangaSpinOff},
		{FromID: 101, RelationType: anilist.MediaRelationSource, Node: sourceManga},
		{FromID: 101, RelationType: anilist.MediaRelationCharacter, Node: characterManga},
		{FromID: 101, RelationType: anilist.MediaRelationParent, Node: parentManga},
		{FromID: 101, RelationType: anilist.MediaRelationCharacter, Node: characterSpecial},
		{FromID: 101, RelationType: legacyAniListRelationChild, Node: childONA},
		{FromID: 101, RelationType: anilist.MediaRelationOther, Node: otherOVA},
		{FromID: 101, RelationType: anilist.MediaRelationOther, Node: otherSpecial},
		{FromID: 101, RelationType: anilist.MediaRelationOther, Node: otherONA},
		{FromID: 101, RelationType: anilist.MediaRelationSideStory, Node: sideManga},
	}

	timeline := BuildWatchOrderTimeline(s2, nodesMap, relations)
	require.Equal(t, uint64(102), timeline.Selected.ID)
	require.Len(t, timeline.MainStoryline, 3)
	require.Equal(t, uint64(101), timeline.MainStoryline[0].ID)
	require.Equal(t, uint64(102), timeline.MainStoryline[1].ID)
	require.Equal(t, uint64(103), timeline.MainStoryline[2].ID)

	require.Len(t, timeline.SideStories, 3)
	require.Equal(t, uint64(104), timeline.SideStories[0].ID)
	require.Equal(t, uint64(112), timeline.SideStories[1].ID)
	require.Equal(t, uint64(113), timeline.SideStories[2].ID)
	require.Equal(t, uint64(101), timeline.SideStoryAnchorByID[104])

	require.Len(t, timeline.ReadingSources, 3)
	require.Equal(t, uint64(105), timeline.ReadingSources[0].ID)
	require.Equal(t, uint64(107), timeline.ReadingSources[1].ID)
	require.Equal(t, uint64(115), timeline.ReadingSources[2].ID)
	require.Len(t, timeline.Alternatives, 1)
	require.Equal(t, uint64(106), timeline.Alternatives[0].ID,
		"a manga spin-off follows its AniList relation, not its reading format")
	for _, section := range [][]WatchOrderNode{
		timeline.MainStoryline, timeline.SideStories, timeline.Alternatives,
		timeline.Summaries, timeline.ReadingSources,
	} {
		for _, node := range section {
			require.NotEqual(t, uint64(108), node.ID,
				"a CHARACTER relation does not make an unrelated manga a reading source")
			require.NotEqual(t, uint64(109), node.ID,
				"a PARENT relation does not make a novel a side-story video")
			require.NotEqual(t, uint64(110), node.ID,
				"a CHARACTER relation does not make a promo special a side story")
			require.NotEqual(t, uint64(111), node.ID,
				"a CHILD relation does not make a cross-franchise ONA a side story")
			require.NotEqual(t, uint64(114), node.ID,
				"an unverified ONA is not included solely by format")
		}
	}
}

func TestMergeWatchOrderTimelinePreservesOrderAndDetectsNewMainRow(t *testing.T) {
	node1 := WatchOrderNode{ID: 1, TitleEnglish: "Show S1", Format: anilist.MediaFormatTv, StartDate: "2020-01-01"}
	node2 := WatchOrderNode{ID: 2, TitleEnglish: "Show S2", Format: anilist.MediaFormatTv, StartDate: "2022-01-01"}
	node3 := WatchOrderNode{ID: 3, TitleEnglish: "Show S3", Format: anilist.MediaFormatTv, StartDate: "2026-10-01"}

	timelineBefore := AnimeWatchOrderTimeline{
		Selected:      node1,
		MainStoryline: []WatchOrderNode{node1, node2},
	}
	initialRecord, newEntries := MergeWatchOrderTimeline(timelineBefore, WatchOrderRecord{}, time.Time{})
	require.Empty(t, newEntries, "initial import should not mark items as newly added")
	require.Len(t, initialRecord.Items, 2)
	require.False(t, initialRecord.Items[0].IsNew)
	timelineAfter := AnimeWatchOrderTimeline{
		Selected:      node1,
		MainStoryline: []WatchOrderNode{node1, node2, node3},
	}

	// The viewer marked progress before the third season was announced.
	markedAt := time.Date(2026, 9, 1, 0, 0, 0, 0, time.UTC)
	merged, addedMain := MergeWatchOrderTimeline(timelineAfter, initialRecord, markedAt)
	require.Len(t, merged.Items, 3)
	require.Len(t, addedMain, 1, "the new main storyline entry should be detected")
	require.Equal(t, uint64(3), uint64(addedMain[0].ID))
	require.True(t, addedMain[0].IsNew)
	require.Equal(t, WatchOrderSectionMain, addedMain[0].Section)
}

func TestMergeWatchOrderTimelineInsertsNewRowsByReleaseDate(t *testing.T) {
	first := WatchOrderNode{ID: 1, TitleEnglish: "Show Season 1", Format: anilist.MediaFormatTv, StartDate: "2010-01-01"}
	newMiddle := WatchOrderNode{ID: 3, TitleEnglish: "Show Season 2", Format: anilist.MediaFormatTv, StartDate: "2012-01-01"}
	storedLater := WatchOrderNode{ID: 2, TitleEnglish: "Show Movie", Format: anilist.MediaFormatMovie, StartDate: "2025-01-01"}
	timeline := AnimeWatchOrderTimeline{
		Selected:      first,
		MainStoryline: []WatchOrderNode{first, newMiddle},
		Alternatives:  []WatchOrderNode{storedLater},
	}
	stored := WatchOrderRecord{Items: []WatchOrderStoredEntry{
		EntryFromNode(first, WatchOrderSectionMain, 0, false, ""),
		EntryFromNode(storedLater, WatchOrderSectionAlternative, 0, false, ""),
	}}

	markedAt := time.Date(2011, 12, 1, 0, 0, 0, 0, time.UTC)
	merged, addedMain := MergeWatchOrderTimeline(timeline, stored, markedAt)
	require.Equal(t, []uint64{1, 3, 2}, []uint64{
		uint64(merged.Items[0].ID), uint64(merged.Items[1].ID), uint64(merged.Items[2].ID),
	})
	require.True(t, merged.Items[1].IsNew)
	require.Len(t, addedMain, 1)
	require.Equal(t, uint64(3), uint64(addedMain[0].ID))
}

func TestWatchOrderSeenSurvivesMergeAndAPIRoundTrip(t *testing.T) {
	show := WatchOrderNode{ID: 1, TitleEnglish: "Show", Format: anilist.MediaFormatTv, StartDate: "2020-01-01"}
	special := WatchOrderNode{ID: 2, TitleEnglish: "Show Special", Format: anilist.MediaFormatSpecial, StartDate: "2021-01-01"}
	timeline := AnimeWatchOrderTimeline{
		Selected:            show,
		MainStoryline:       []WatchOrderNode{show},
		SideStories:         []WatchOrderNode{special},
		SideStoryAnchorByID: map[uint64]uint64{special.ID: show.ID},
	}
	stored := WatchOrderRecord{
		WatchlistID: "tt1",
		Title:       "Show",
		Items: []WatchOrderStoredEntry{{
			ID: FlexUint64(special.ID), TitleEnglish: special.TitleEnglish,
			Format: anilist.MediaFormatSpecial, Section: WatchOrderSectionSideStory, Seen: true,
		}},
	}

	merged, _ := MergeWatchOrderTimeline(timeline, stored, time.Time{})
	var mergedSpecial *WatchOrderStoredEntry
	for i := range merged.Items {
		if uint64(merged.Items[i].ID) == special.ID {
			mergedSpecial = &merged.Items[i]
		}
	}
	require.NotNil(t, mergedSpecial)
	require.True(t, mergedSpecial.Seen, "a refresh must keep the manual Seen flag")

	apiRec := apiWatchOrderRecord(merged)
	require.NotNil(t, apiRec.Items)
	var apiSpecial *watchlistapi.WatchOrderStoredEntry
	for i := range *apiRec.Items {
		if (*apiRec.Items)[i].Id == int64(special.ID) {
			apiSpecial = &(*apiRec.Items)[i]
		}
	}
	require.NotNil(t, apiSpecial)
	require.NotNil(t, apiSpecial.Seen)
	require.True(t, *apiSpecial.Seen, "the API response carries the Seen flag")

	roundTrip := domainWatchOrderRecord(apiRec)
	var roundTripSpecial *WatchOrderStoredEntry
	for i := range roundTrip.Items {
		if uint64(roundTrip.Items[i].ID) == special.ID {
			roundTripSpecial = &roundTrip.Items[i]
		}
	}
	require.NotNil(t, roundTripSpecial)
	require.True(t, roundTripSpecial.Seen, "saving the API body keeps the Seen flag")
}

func TestMergeWatchOrderTimelineAppliesOverrides(t *testing.T) {
	node := WatchOrderNode{ID: 1, TitleEnglish: "Show S1", Format: anilist.MediaFormatOna, StartDate: "2020-01-01"}
	timeline := AnimeWatchOrderTimeline{Selected: node, MainStoryline: []WatchOrderNode{node}}

	for _, tc := range []struct {
		name     string
		override map[watchOrderOverrideField]string
		id       string
		format   anilist.MediaFormat
		section  WatchOrderSection
	}{
		{"format override", map[watchOrderOverrideField]string{watchOrderOverrideFieldFormat: string(anilist.MediaFormatTv)}, "1", anilist.MediaFormatTv, WatchOrderSectionMain},
		{"section override", map[watchOrderOverrideField]string{watchOrderOverrideFieldSection: string(WatchOrderSectionSideStory)}, "1", anilist.MediaFormatOna, WatchOrderSectionSideStory},
		{"unknown node", map[watchOrderOverrideField]string{watchOrderOverrideFieldFormat: string(anilist.MediaFormatTv)}, "99", anilist.MediaFormatOna, WatchOrderSectionMain},
	} {
		t.Run(tc.name, func(t *testing.T) {
			stored := WatchOrderRecord{Overrides: map[string]map[watchOrderOverrideField]string{tc.id: tc.override}}
			merged, _ := MergeWatchOrderTimeline(timeline, stored, time.Time{})

			require.Len(t, merged.Items, 1)
			require.Equal(t, tc.format, merged.Items[0].Format)
			require.Equal(t, tc.section, merged.Items[0].Section)
			require.Equal(t, tc.override, merged.Overrides[tc.id], "overrides survive the merge")
		})
	}
}

// A walk that loses a related node (AniList 404s one edge) must not erase the
// rows the user already has, because Seen marks and link pins live only here.
func TestMergeWatchOrderTimelineKeepsRowsAMissingFetchWouldDrop(t *testing.T) {
	show := WatchOrderNode{ID: 1, TitleEnglish: "Show", Format: anilist.MediaFormatTv, StartDate: "2020-01-01"}
	ova := WatchOrderNode{ID: 2, TitleEnglish: "Show OVA", Format: anilist.MediaFormatOva, StartDate: "2021-01-01"}
	full := AnimeWatchOrderTimeline{
		Selected:            show,
		MainStoryline:       []WatchOrderNode{show},
		SideStories:         []WatchOrderNode{ova},
		SideStoryAnchorByID: map[uint64]uint64{ova.ID: show.ID},
	}

	imported, _ := MergeWatchOrderTimeline(full, WatchOrderRecord{}, time.Time{})
	require.Len(t, imported.Items, 2)
	for i := range imported.Items {
		if uint64(imported.Items[i].ID) == ova.ID {
			imported.Items[i].Seen = true
			imported.Items[i].LinkedWatchlistID = "tt2"
		}
	}

	partial := AnimeWatchOrderTimeline{Selected: show, MainStoryline: []WatchOrderNode{show}}
	merged, addedMain := MergeWatchOrderTimeline(partial, imported, time.Time{})

	require.Empty(t, addedMain)
	require.Len(t, merged.Items, 2, "the row with user state survives a partial fetch")
	require.Equal(t, ova.ID, uint64(merged.Items[1].ID))
	require.True(t, merged.Items[1].Seen, "the Seen mark must not disappear")
	require.Equal(t, "tt2", merged.Items[1].LinkedWatchlistID, "the link pin must not disappear")
}

// A hand-ordered record places every row; a refresh that returns fewer rows must
// not silently rewrite the layout the user built.
func TestMergeWatchOrderTimelineKeepsHandOrderedRowsAMissingFetchWouldDrop(t *testing.T) {
	show := WatchOrderNode{ID: 1, TitleEnglish: "Show", Format: anilist.MediaFormatTv, StartDate: "2020-01-01"}
	first := WatchOrderNode{ID: 2, TitleEnglish: "Show First OVA", Format: anilist.MediaFormatOva, StartDate: "2019-01-01"}
	second := WatchOrderNode{ID: 3, TitleEnglish: "Show Second OVA", Format: anilist.MediaFormatOva, StartDate: "2021-01-01"}
	full := AnimeWatchOrderTimeline{
		Selected:      show,
		MainStoryline: []WatchOrderNode{show},
		SideStories:   []WatchOrderNode{first, second},
	}

	imported, _ := MergeWatchOrderTimeline(full, WatchOrderRecord{}, time.Time{})
	require.Len(t, imported.Items, 3)
	// The user dragged the franchise into release order: second OVA, first OVA, show.
	stored := imported
	stored.ManualOrder = true
	stored.Items = []WatchOrderStoredEntry{
		imported.Items[indexOfWatchOrderEntry(t, imported, second.ID)],
		imported.Items[indexOfWatchOrderEntry(t, imported, first.ID)],
		imported.Items[indexOfWatchOrderEntry(t, imported, show.ID)],
	}

	partial := AnimeWatchOrderTimeline{Selected: show, MainStoryline: []WatchOrderNode{show}}
	merged, _ := MergeWatchOrderTimeline(partial, stored, time.Time{})

	require.Len(t, merged.Items, 3, "a hand-ordered franchise keeps every row it had")
	require.Equal(t, []uint64{3, 2, 1}, []uint64{
		uint64(merged.Items[0].ID), uint64(merged.Items[1].ID), uint64(merged.Items[2].ID),
	})
}

func girlfriendsFranchiseRecord() WatchOrderRecord {
	return WatchOrderRecord{
		AniListID:   113813,
		WatchlistID: "tt13463778",
		Title:       "Example Series D",
		Items: []WatchOrderStoredEntry{
			EntryFromNode(WatchOrderNode{
				ID: 99943, TitleEnglish: "Rent-A-Girlfriend",
				TitleRomaji: "Kanojo, Okarishimasu", Format: anilist.MediaFormatManga,
			}, WatchOrderSectionReading, 0, false, ""),
			EntryFromNode(WatchOrderNode{
				ID: 113813, TitleEnglish: "Rent-a-Girlfriend",
				TitleRomaji: "Kanojo, Okarishimasu", Format: anilist.MediaFormatTv,
			}, WatchOrderSectionMain, 0, false, ""),
			EntryFromNode(WatchOrderNode{
				ID: 124410, TitleEnglish: "Rent-a-Girlfriend Season 2",
				TitleRomaji: "Kanojo, Okarishimasu 2nd Season", Format: anilist.MediaFormatTv,
			}, WatchOrderSectionMain, 0, false, ""),
		},
	}
}

func TestAniListClientWatchOrderSkipsMissingRelationNodes(t *testing.T) {
	server := stubAniListServer(t, func(op string, id uint64, _ string) (int, string) {
		switch op {
		case "MediaRelations":
			if id == 12590266 {
				return 0, `{"data":{"Media":{"id":12590266,"format":"TV","title":{"romaji":"Cyberpunk: Edgerunners","english":"Cyberpunk: Edgerunners"},"relations":{"edges":[{"relationType":"ALTERNATIVE","node":{"id":185521,"format":"TV"}}]}}}}`
			}
			if id == 185521 {
				return http.StatusNotFound, `{"data":{"Media":null},"errors":[{"message":"Not Found."}]}`
			}
			return 0, `{}`
		default:
			return 0, `{}`
		}
	})
	client := NewAniListClient(server.URL, server.Client())
	timeline, err := client.FetchWatchOrderGraph(context.Background(), 12590266, "Cyberpunk: Edgerunners")
	require.NoError(t, err, "404 on related edge must not fail the watch order fetch")
	require.NotNil(t, timeline)
	require.Equal(t, uint64(12590266), timeline.Selected.ID)
}
