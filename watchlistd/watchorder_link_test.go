package watchlist

import (
	"testing"

	"github.com/stretchr/testify/require"
)

// A source manga often shares the anime's title, and "al:..." sorts first.
func TestWatchOrderEntryLinkMatchesOnlyTheRowMedium(t *testing.T) {
	anime := MediaItem{ID: "tt991001", Type: MediaTypeTV, Title: "Shared Title"}
	manga := MediaItem{ID: "al:manga:991001", Type: MediaTypeManga, Title: "Shared Title"}
	media := []MediaItem{manga, anime}

	animeRow := WatchOrderStoredEntry{ID: 1, TitleEnglish: "Shared Title"}
	linked, found := watchOrderEntryLink(WatchOrderRecord{}, animeRow, watchOrderItemsByID(media), media)
	require.True(t, found)
	require.Equal(t, "tt991001", linked.ID)

	readingRow := WatchOrderStoredEntry{ID: 2, TitleEnglish: "Shared Title",
		Section: WatchOrderSectionReading}
	linked, found = watchOrderEntryLink(WatchOrderRecord{}, readingRow, watchOrderItemsByID(media), media)
	require.True(t, found)
	require.Equal(t, "al:manga:991001", linked.ID)
}
