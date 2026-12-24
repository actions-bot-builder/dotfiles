package watchlist

import (
	"testing"

	"github.com/actions-bot-builder/dotfiles/watchlistd/anilist"
	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	watchorder "github.com/actions-bot-builder/dotfiles/watchlistd/watchorder"
	"github.com/stretchr/testify/require"
)

func displayOrderByID(rec watchorder.WatchOrderRecord, media []core.MediaItem) map[int64]int {
	view := watchorder.ApiWatchOrderRecordWithMedia(rec, media)
	positions := make(map[int64]int, len(*view.Items))
	for _, entry := range *view.Items {
		positions[entry.Id] = *entry.DisplayOrder
	}
	return positions
}

func TestDisplayOrderPutsTheRecordOwnSideFirst(t *testing.T) {
	record := watchorder.WatchOrderRecord{
		WatchlistID: "tt_display_anime", Title: "Display Anime",
		Items: []watchorder.WatchOrderStoredEntry{
			{ID: 1, TitleEnglish: "Display Anime Manga", Format: anilist.MediaFormatManga, Section: watchorder.WatchOrderSectionReading, StartDate: "2016-01-01"},
			{ID: 2, TitleEnglish: "Display Anime Season 2", Format: anilist.MediaFormatTv, Section: watchorder.WatchOrderSectionMain, StartDate: "2021-01-01"},
			{ID: 3, TitleEnglish: "Display Anime", Format: anilist.MediaFormatTv, Section: watchorder.WatchOrderSectionMain, StartDate: "2018-01-01"},
			{ID: 4, TitleEnglish: "Display Anime Recap", Format: anilist.MediaFormatMovie, Section: watchorder.WatchOrderSectionSummary, StartDate: "2017-01-01"},
		},
	}
	anime := core.MediaItem{ID: "tt_display_anime", Type: core.MediaTypeTV, Title: "Display Anime"}
	require.Equal(t, map[int64]int{4: 0, 3: 1, 2: 2, 1: 3}, displayOrderByID(record, []core.MediaItem{anime}),
		"the anime side runs first, each side in release order")

	manga := core.MediaItem{ID: "tt_display_anime", Type: core.MediaTypeManga, Title: "Display Anime"}
	require.Equal(t, map[int64]int{1: 0, 4: 1, 3: 2, 2: 3}, displayOrderByID(record, []core.MediaItem{manga}),
		"a manga title shows its reading side first")
}

func TestDisplayOrderKeepsTheHandOrderedRows(t *testing.T) {
	record := watchorder.WatchOrderRecord{
		WatchlistID: "tt_display_anime", Title: "Display Anime", ManualOrder: true,
		Items: []watchorder.WatchOrderStoredEntry{
			{ID: 2, TitleEnglish: "Display Anime Season 2", Format: anilist.MediaFormatTv, Section: watchorder.WatchOrderSectionMain, StartDate: "2021-01-01"},
			{ID: 1, TitleEnglish: "Display Anime Manga", Format: anilist.MediaFormatManga, Section: watchorder.WatchOrderSectionReading, StartDate: "2016-01-01"},
			{ID: 3, TitleEnglish: "Display Anime", Format: anilist.MediaFormatTv, Section: watchorder.WatchOrderSectionMain, StartDate: "2018-01-01"},
		},
	}
	anime := core.MediaItem{ID: "tt_display_anime", Type: core.MediaTypeTV, Title: "Display Anime"}
	require.Equal(t, map[int64]int{2: 0, 1: 1, 3: 2}, displayOrderByID(record, []core.MediaItem{anime}))
}
