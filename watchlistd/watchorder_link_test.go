package watchlist

import (
	"testing"

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	watchorder "github.com/actions-bot-builder/dotfiles/watchlistd/watchorder"
	"github.com/stretchr/testify/require"
)

// A source manga often shares the anime's title, and "al:..." sorts first.
func TestWatchOrderEntryLinkMatchesOnlyTheRowMedium(t *testing.T) {
	anime := core.MediaItem{ID: "tt991001", Type: core.MediaTypeTV, Title: "Shared Title"}
	manga := core.MediaItem{ID: "al:manga:991001", Type: core.MediaTypeManga, Title: "Shared Title"}
	media := []core.MediaItem{manga, anime}

	animeRow := watchorder.WatchOrderStoredEntry{ID: 1, TitleEnglish: "Shared Title"}
	linked, found := watchorder.WatchOrderEntryLink(watchorder.WatchOrderRecord{}, animeRow, watchorder.WatchOrderItemsByID(media), media)
	require.True(t, found)
	require.Equal(t, "tt991001", linked.ID)

	readingRow := watchorder.WatchOrderStoredEntry{ID: 2, TitleEnglish: "Shared Title",
		Section: watchorder.WatchOrderSectionReading}
	linked, found = watchorder.WatchOrderEntryLink(watchorder.WatchOrderRecord{}, readingRow, watchorder.WatchOrderItemsByID(media), media)
	require.True(t, found)
	require.Equal(t, "al:manga:991001", linked.ID)
}
