package watchlist

import (
	"encoding/json"
	"os"
	"path/filepath"
	"strconv"
	"testing"

	"github.com/actions-bot-builder/dotfiles/watchlistd/anilist"
	watchorder "github.com/actions-bot-builder/dotfiles/watchlistd/watchorder"
	"github.com/stretchr/testify/require"
)

// watchOrderLayoutCase is a synthetic watch order with its season (group) and
// progress unit (number): a split cour keeps its group and moves one unit past it.
type watchOrderLayoutCase struct {
	WatchlistID  string            `json:"watchlist_id"`
	AniListID    uint64            `json:"anilist_id"`
	Title        string            `json:"title"`
	Count        int               `json:"count"`
	AiredUnits   int               `json:"aired_units"`
	Continuation map[string]string `json:"continuation"`
	Items        []struct {
		ID           uint64                       `json:"id"`
		TitleEnglish string                       `json:"title_english"`
		TitleRomaji  string                       `json:"title_romaji"`
		Format       anilist.MediaFormat          `json:"format"`
		Section      watchorder.WatchOrderSection `json:"section"`
		Status       anilist.MediaStatus          `json:"status"`
		StartDate    string                       `json:"start_date"`
		Group        int                          `json:"group"`
		Number       int                          `json:"number"`
	} `json:"items"`
}

func loadWatchOrderLayoutCases(t fixtureTestingT) []watchOrderLayoutCase {
	t.Helper()
	var cases []watchOrderLayoutCase
	data, err := os.ReadFile(filepath.Join("testdata", "synthetic", "season_layout.json"))
	require.NoError(t, err)
	require.NoError(t, json.Unmarshal(data, &cases))
	require.NotEmpty(t, cases)
	return cases
}

func layoutRecord(test watchOrderLayoutCase) watchorder.WatchOrderRecord {
	record := watchorder.WatchOrderRecord{
		AniListID:   watchorder.FlexUint64(test.AniListID),
		WatchlistID: test.WatchlistID,
		Title:       test.Title,
	}
	for _, item := range test.Items {
		record.Items = append(record.Items, watchorder.WatchOrderStoredEntry{
			ID:           watchorder.FlexUint64(item.ID),
			TitleEnglish: item.TitleEnglish,
			TitleRomaji:  item.TitleRomaji,
			Format:       item.Format,
			Section:      item.Section,
			Status:       item.Status,
			StartDate:    item.StartDate,
		})
	}
	return record
}

func TestWatchOrderSeasonLayoutOnSyntheticRecords(t *testing.T) {
	const capturedOn = "2026-11-22"
	for _, test := range loadWatchOrderLayoutCases(t) {
		seasons := watchorder.BuildWatchOrderSeasonsForDate(layoutRecord(test), capturedOn)
		require.Equal(t, test.Count, seasons.Count, "%s: season count", test.Title)
		require.Equal(t, test.AiredUnits, seasons.AiredUnits(), "%s: aired units", test.Title)
		require.Len(t, seasons.Continuation, len(test.Continuation), "%s: continuations", test.Title)
		for season, start := range test.Continuation {
			number, err := strconv.Atoi(season)
			require.NoError(t, err)
			require.Equal(t, start, seasons.Continuation[number],
				"%s: continuation of season %s", test.Title, season)
		}
		for _, item := range test.Items {
			id := item.ID
			require.Equal(t, item.Group, seasons.NumberByEntry[id],
				"%s: row %d season", test.Title, id)
			require.Equal(t, item.Number, seasons.UnitByEntry[id],
				"%s: row %d progress unit", test.Title, id)
		}
	}
}
