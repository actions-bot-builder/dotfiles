package watchlist

import (
	"os"
	"path/filepath"
	"testing"
	"time"

	"github.com/actions-bot-builder/dotfiles/watchlistd/anilist"
	"github.com/stretchr/testify/require"
)

// watchOrderFixture is a small synthetic watch_orders.json produced in the Qt format.
const watchOrderFixture = watchOrdersFilename

func copyWatchOrderFixture(t *testing.T) (baseDir string, raw []byte) {
	t.Helper()
	baseDir = t.TempDir()
	raw, err := os.ReadFile(filepath.Join("testdata", "journal", watchOrderFixture))
	require.NoError(t, err)
	require.NoError(t, os.WriteFile(filepath.Join(baseDir, watchOrdersFilename), raw, 0o644))
	return baseDir, raw
}

func TestLoadWatchOrdersReadsTheSyntheticQtFile(t *testing.T) {
	baseDir, _ := copyWatchOrderFixture(t)
	orders, err := LoadWatchOrders(baseDir)
	require.NoError(t, err)
	require.Len(t, orders, 2)

	series, _, found := FindWatchOrderRecord(orders, "test:series-b", 0, "Example Series")
	require.True(t, found)
	require.Equal(t, uint64(101), uint64(series.AniListID))
	require.Equal(t, "test:series-b", series.WatchlistID)
	require.NotNil(t, series.LastCheckedAt)
	require.Len(t, series.Items, 3)

	sections := map[WatchOrderSection]int{}
	for _, item := range series.Items {
		sections[item.Section]++
	}
	require.Equal(t, map[WatchOrderSection]int{
		WatchOrderSectionMain: 1, WatchOrderSectionAlternative: 1, WatchOrderSectionReading: 1,
	}, sections)

	franchise, _, found := FindWatchOrderRecord(orders, "", 202, "Example Franchise")
	require.True(t, found, "records must be found by AniList id as well")
	require.Len(t, franchise.Items, 3)

	anchored := 0
	var flaggedNew int
	for _, item := range franchise.Items {
		if item.Section == WatchOrderSectionSideStory {
			require.NotZero(t, item.AnchorID, "side stories carry their main-line anchor")
			anchored++
		}
		if item.IsNew {
			flaggedNew++
		}
	}
	require.Equal(t, 2, anchored)
	require.Positive(t, flaggedNew, "new entries keep their flag across a load")
}

// Watch-order changes carry only a signal; the SSE handler reads the complete
// decorated revision after waking.
func TestSavingWatchOrdersBroadcastsAChange(t *testing.T) {
	_, baseDir, _ := setupTestApp(t)
	subscription := GlobalHub.Subscribe()
	t.Cleanup(func() { GlobalHub.Unsubscribe(subscription) })

	save := func(title string) {
		record := WatchOrderRecord{
			AniListID: 101, WatchlistID: "tt9990001", Title: title,
			Items: []WatchOrderStoredEntry{{
				ID: 101, TitleEnglish: title, Format: anilist.MediaFormatTv, Section: WatchOrderSectionMain,
				StartDate: "2020-01-01",
			}},
		}
		require.NoError(t, ReplaceWatchOrders(baseDir,
			map[string]WatchOrderRecord{recordKey(record): record}))
	}

	for _, title := range []string{"Broadcast Show", "Broadcast Show Renamed"} {
		save(title)
		select {
		case <-subscription:
		case <-time.After(2 * time.Second):
			t.Fatal("a watch-order save must broadcast a change")
		}
	}
	baseRevision, err := GetRevision()
	require.NoError(t, err)
	require.NotEqual(t, baseRevision, decorateWatchlistRevision(baseDir, baseRevision),
		"watch_orders.json contributes to the complete revision")
}

func TestSaveWatchOrdersReformatsTheSyntheticFileWithoutLosingData(t *testing.T) {
	baseDir, _ := copyWatchOrderFixture(t)
	orders, err := LoadWatchOrders(baseDir)
	require.NoError(t, err)

	require.NoError(t, ReplaceWatchOrders(baseDir, orders))
	saved, err := os.ReadFile(filepath.Join(baseDir, watchOrdersFilename))
	require.NoError(t, err)
	reloaded, err := LoadWatchOrders(baseDir)
	require.NoError(t, err)
	require.Equal(t, orders, reloaded)

	require.NoError(t, ReplaceWatchOrders(baseDir, reloaded))
	savedAgain, err := os.ReadFile(filepath.Join(baseDir, watchOrdersFilename))
	require.NoError(t, err)
	require.Equal(t, string(saved), string(savedAgain),
		"repeated saves must keep the canonical file byte-identical")
}
