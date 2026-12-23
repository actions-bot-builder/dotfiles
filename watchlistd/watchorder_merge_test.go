package watchlist

import (
	"os"
	"path/filepath"
	"testing"
	"time"

	"github.com/stretchr/testify/require"
)

func TestPruneDuplicateWatchOrdersKeepsManualRelativeOrderAndMergesOverrides(t *testing.T) {
	older := time.Date(2026, 1, 1, 0, 0, 0, 0, time.UTC)
	newer := time.Date(2026, 11, 1, 0, 0, 0, 0, time.UTC)
	orders := map[string]WatchOrderRecord{
		"al:100": {
			AniListID: 100, Title: "Duplicate Show", LastCheckedAt: &older, ManualOrder: true,
			Overrides: map[string]map[watchOrderOverrideField]string{"2": {watchOrderOverrideFieldSeason: "2"}},
			Items: []WatchOrderStoredEntry{
				{ID: 2, TitleEnglish: "B", Section: WatchOrderSectionMain, Seen: true},
				{ID: 1, TitleEnglish: "A", Section: WatchOrderSectionMain},
			},
		},
		"tt100": {
			AniListID: 100, WatchlistID: "tt100", Title: "Duplicate Show", LastCheckedAt: &newer,
			Overrides: map[string]map[watchOrderOverrideField]string{"2": {watchOrderOverrideFieldSection: string(WatchOrderSectionReading)}},
			Items: []WatchOrderStoredEntry{
				{ID: 1, TitleEnglish: "A", Section: WatchOrderSectionMain},
				{ID: 2, TitleEnglish: "B", Section: WatchOrderSectionMain},
				{ID: 3, TitleEnglish: "C", Section: WatchOrderSectionMain},
			},
		},
	}

	pruned, err := pruneDuplicateWatchOrders(orders)
	require.NoError(t, err)
	require.Len(t, pruned, 1)
	merged := pruned["tt100"]
	require.True(t, merged.ManualOrder)
	require.True(t, merged.LastCheckedAt.Equal(newer), "provider freshness still comes from the newer record")
	require.Equal(t, map[watchOrderOverrideField]string{watchOrderOverrideFieldSeason: "2", watchOrderOverrideFieldSection: string(WatchOrderSectionReading)}, merged.Overrides["2"])
	ids := make([]uint64, 0, len(merged.Items))
	for _, entry := range merged.Items {
		ids = append(ids, uint64(entry.ID))
	}
	require.Equal(t, []uint64{2, 1, 3}, ids)
	require.True(t, merged.Items[0].Seen, "row user state survives the provider refresh")
}

func TestPruneDuplicateWatchOrdersRetainsRowsWithOverrides(t *testing.T) {
	orders := map[string]WatchOrderRecord{
		"al:100": {
			AniListID: 100, Title: "Duplicate Show",
			Overrides: map[string]map[watchOrderOverrideField]string{"4": {watchOrderOverrideFieldSection: string(WatchOrderSectionSideStory)}},
			Items:     []WatchOrderStoredEntry{{ID: 4, Section: WatchOrderSectionSideStory}},
		},
		"tt100": {
			AniListID: 100, WatchlistID: "tt100", Title: "Duplicate Show",
			Items: []WatchOrderStoredEntry{{ID: 1, Section: WatchOrderSectionMain}},
		},
	}

	pruned, err := pruneDuplicateWatchOrders(orders)
	require.NoError(t, err)
	require.Equal(t, []uint64{1, 4}, watchOrderEntryIDs(pruned["tt100"].Items))
}

func TestLoadWatchOrdersRejectsConflictingManualSequences(t *testing.T) {
	baseDir := t.TempDir()
	path := filepath.Join(baseDir, watchOrdersFilename)
	raw := []byte(`{"orders":{"al:100":{"anilist_id":"100","title":"Duplicate Show","manual_order":true,"items":[{"id":"2","section":"main","new":false},{"id":"1","section":"main","new":false}]},"tt100":{"anilist_id":"100","watchlist_id":"tt100","title":"Duplicate Show","last_checked_at":"2026-11-01T00:00:00Z","manual_order":true,"items":[{"id":"1","section":"main","new":false},{"id":"2","section":"main","new":false},{"id":"3","section":"main","new":false}]}}}`)
	require.NoError(t, os.WriteFile(path, raw, 0o644))

	_, err := LoadWatchOrders(baseDir)
	require.ErrorContains(t, err, "conflicting manual watch orders require reconciliation")
	stored, err := os.ReadFile(path)
	require.NoError(t, err)
	require.Equal(t, raw, stored, "a conflict must not rewrite either order")
}

func watchOrderEntryIDs(items []WatchOrderStoredEntry) []uint64 {
	ids := make([]uint64, 0, len(items))
	for _, entry := range items {
		ids = append(ids, uint64(entry.ID))
	}
	return ids
}
