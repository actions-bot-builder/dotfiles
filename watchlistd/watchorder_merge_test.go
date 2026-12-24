package watchlist

import (
	"os"
	"path/filepath"
	"testing"
	"time"

	watchorder "github.com/actions-bot-builder/dotfiles/watchlistd/watchorder"
	"github.com/stretchr/testify/require"
)

func TestPruneDuplicateWatchOrdersKeepsManualRelativeOrderAndMergesOverrides(t *testing.T) {
	older := time.Date(2026, 1, 1, 0, 0, 0, 0, time.UTC)
	newer := time.Date(2026, 11, 1, 0, 0, 0, 0, time.UTC)
	orders := map[string]watchorder.WatchOrderRecord{
		"al:100": {
			AniListID: 100, Title: "Duplicate Show", LastCheckedAt: &older, ManualOrder: true,
			Overrides: map[string]map[watchorder.WatchOrderOverrideField]string{"2": {watchorder.WatchOrderOverrideFieldSeason: "2"}},
			Items: []watchorder.WatchOrderStoredEntry{
				{ID: 2, TitleEnglish: "B", Section: watchorder.WatchOrderSectionMain, Seen: true},
				{ID: 1, TitleEnglish: "A", Section: watchorder.WatchOrderSectionMain},
			},
		},
		"tt100": {
			AniListID: 100, WatchlistID: "tt100", Title: "Duplicate Show", LastCheckedAt: &newer,
			Overrides: map[string]map[watchorder.WatchOrderOverrideField]string{"2": {watchorder.WatchOrderOverrideFieldSection: string(watchorder.WatchOrderSectionReading)}},
			Items: []watchorder.WatchOrderStoredEntry{
				{ID: 1, TitleEnglish: "A", Section: watchorder.WatchOrderSectionMain},
				{ID: 2, TitleEnglish: "B", Section: watchorder.WatchOrderSectionMain},
				{ID: 3, TitleEnglish: "C", Section: watchorder.WatchOrderSectionMain},
			},
		},
	}

	pruned, err := watchorder.PruneDuplicateWatchOrders(orders)
	require.NoError(t, err)
	require.Len(t, pruned, 1)
	merged := pruned["tt100"]
	require.True(t, merged.ManualOrder)
	require.True(t, merged.LastCheckedAt.Equal(newer), "provider freshness still comes from the newer record")
	require.Equal(t, map[watchorder.WatchOrderOverrideField]string{watchorder.WatchOrderOverrideFieldSeason: "2", watchorder.WatchOrderOverrideFieldSection: string(watchorder.WatchOrderSectionReading)}, merged.Overrides["2"])
	ids := make([]uint64, 0, len(merged.Items))
	for _, entry := range merged.Items {
		ids = append(ids, uint64(entry.ID))
	}
	require.Equal(t, []uint64{2, 1, 3}, ids)
	require.True(t, merged.Items[0].Seen, "row user state survives the provider refresh")
}

func TestPruneDuplicateWatchOrdersRetainsRowsWithOverrides(t *testing.T) {
	orders := map[string]watchorder.WatchOrderRecord{
		"al:100": {
			AniListID: 100, Title: "Duplicate Show",
			Overrides: map[string]map[watchorder.WatchOrderOverrideField]string{"4": {watchorder.WatchOrderOverrideFieldSection: string(watchorder.WatchOrderSectionSideStory)}},
			Items:     []watchorder.WatchOrderStoredEntry{{ID: 4, Section: watchorder.WatchOrderSectionSideStory}},
		},
		"tt100": {
			AniListID: 100, WatchlistID: "tt100", Title: "Duplicate Show",
			Items: []watchorder.WatchOrderStoredEntry{{ID: 1, Section: watchorder.WatchOrderSectionMain}},
		},
	}

	pruned, err := watchorder.PruneDuplicateWatchOrders(orders)
	require.NoError(t, err)
	require.Equal(t, []uint64{1, 4}, watchOrderEntryIDs(pruned["tt100"].Items))
}

func TestLoadWatchOrdersRejectsConflictingManualSequences(t *testing.T) {
	baseDir := t.TempDir()
	path := filepath.Join(baseDir, watchorder.WatchOrdersFilename)
	raw := []byte(`{"orders":{"al:100":{"anilist_id":"100","title":"Duplicate Show","manual_order":true,"items":[{"id":"2","section":"main","new":false},{"id":"1","section":"main","new":false}]},"tt100":{"anilist_id":"100","watchlist_id":"tt100","title":"Duplicate Show","last_checked_at":"2026-11-01T00:00:00Z","manual_order":true,"items":[{"id":"1","section":"main","new":false},{"id":"2","section":"main","new":false},{"id":"3","section":"main","new":false}]}}}`)
	require.NoError(t, os.WriteFile(path, raw, 0o644))

	_, err := watchorder.LoadWatchOrders(baseDir)
	require.ErrorContains(t, err, "conflicting manual watch orders require reconciliation")
	stored, err := os.ReadFile(path)
	require.NoError(t, err)
	require.Equal(t, raw, stored, "a conflict must not rewrite either order")
}

func watchOrderEntryIDs(items []watchorder.WatchOrderStoredEntry) []uint64 {
	ids := make([]uint64, 0, len(items))
	for _, entry := range items {
		ids = append(ids, uint64(entry.ID))
	}
	return ids
}
