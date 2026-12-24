package watchlist

import (
	"encoding/json/v2"
	"fmt"
	"os"
	"path/filepath"
	"runtime"
	"sync"
	"testing"
	"time"

	"github.com/actions-bot-builder/dotfiles/libs/go-common/filelock"
	"github.com/actions-bot-builder/dotfiles/watchlistd/anilist"
	app "github.com/actions-bot-builder/dotfiles/watchlistd/app"
	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	storage "github.com/actions-bot-builder/dotfiles/watchlistd/storage"
	watchorder "github.com/actions-bot-builder/dotfiles/watchlistd/watchorder"
	"github.com/stretchr/testify/require"
)

func TestCanonicalWatchOrdersMatchesQtFormatAndIsStable(t *testing.T) {
	checked := time.Date(2026, 11, 7, 13, 15, 27, 594028780, time.UTC)
	record := func(title string) watchorder.WatchOrderRecord {
		return watchorder.WatchOrderRecord{
			AniListID:     379,
			WatchlistID:   "tt9000003",
			Title:         title,
			LastCheckedAt: &checked,
			Items: []watchorder.WatchOrderStoredEntry{{
				ID: 564, TitleEnglish: "Example Series E Side Story", Format: anilist.MediaFormatOva,
				StartDate: "2001-03-07", Section: watchorder.WatchOrderSectionAlternative,
				Seen: true,
			}},
		}
	}

	first, err := core.MarshalIndentFour(watchorder.CanonicalWatchOrders(map[string]watchorder.WatchOrderRecord{
		"tt9000003":     record("Example Series E"),
		"test:series-a": record("Example Series A"),
	}), json.Deterministic(true))
	require.NoError(t, err)
	second, err := core.MarshalIndentFour(watchorder.CanonicalWatchOrders(map[string]watchorder.WatchOrderRecord{
		"test:series-a": record("Example Series A"),
		"tt9000003":     record("Example Series E"),
	}), json.Deterministic(true))
	require.NoError(t, err)
	require.Equal(t, string(first), string(second), "map iteration order must not affect the file")

	text := string(first)
	require.Contains(t, text, "\n    \"orders\": {", "Qt writes 4-space indentation")
	require.Contains(t, text, `"last_checked_at": "2026-11-07T13:15:27.594Z"`)
	require.Contains(t, text, `"anchor_id": "0"`)
	require.Contains(t, text, `"seen": true`)
	require.NotContains(t, text, `"title_romaji": ""`, "empty strings are omitted")
}

func TestRecordMatchesTitleRejectsAnotherShowsFranchise(t *testing.T) {
	corrupt := girlfriendsFranchiseRecord()
	require.False(t, watchorder.RecordMatchesTitle(corrupt, "Example Series D"),
		"Rent-a-Girlfriend is a different show and its rows must not pass as this title")

	linked := corrupt
	linked.Items = append([]watchorder.WatchOrderStoredEntry(nil), corrupt.Items...)
	linked.Items[1].LinkedWatchlistID = "tt_other_title"
	require.True(t, watchorder.RecordMatchesTitle(linked, "Example Series D"))

	heavenly := watchorder.WatchOrderRecord{
		AniListID: 155783, WatchlistID: "tt22817632", Title: "Heavenly Delusion",
		Items: []watchorder.WatchOrderStoredEntry{
			watchorder.EntryFromNode(watchorder.WatchOrderNode{
				ID: 101942, TitleEnglish: "Heavenly Delusion",
				TitleRomaji: "Tengoku Daimakyou", Format: anilist.MediaFormatManga,
			}, watchorder.WatchOrderSectionReading, 0, false, ""),
			watchorder.EntryFromNode(watchorder.WatchOrderNode{
				ID: 155783, TitleEnglish: "Tengoku Daimakyo",
				TitleRomaji: "Tengoku Daimakyou", Format: anilist.MediaFormatTv,
			}, watchorder.WatchOrderSectionMain, 0, false, ""),
		},
	}
	require.True(t, watchorder.RecordMatchesTitle(heavenly, "Heavenly Delusion"))

	require.True(t, watchorder.RecordMatchesTitle(watchorder.WatchOrderRecord{}, "Any Title"),
		"an empty record has nothing to contradict")
	require.True(t, watchorder.RecordMatchesTitle(corrupt, ""), "a blank title has nothing to compare")

	renamed := watchorder.WatchOrderRecord{
		AniListID: 900001, WatchlistID: "tt990001", Title: "Example Anime",
		Items: []watchorder.WatchOrderStoredEntry{
			watchorder.EntryFromNode(watchorder.WatchOrderNode{ID: 900001, TitleEnglish: "Example Anime", Format: anilist.MediaFormatTv},
				watchorder.WatchOrderSectionMain, 0, false, ""),
		},
	}
	kept, dropped := watchorder.WatchOrderRecordForTitle(renamed, "My Custom Watchlist Title")
	require.False(t, dropped)
	require.Len(t, kept.Items, 1)
}

func TestWatchOrdersKeepManualOrderAcrossDaemonRewrite(t *testing.T) {
	baseDir := t.TempDir()
	path := filepath.Join(baseDir, watchorder.WatchOrdersFilename)
	raw := `{"orders":{"tt1234567":{"anilist_id":"101","watchlist_id":"tt1234567","title":"Reordered","manual_order":true,"items":[{"id":"101","section":"main","anchor_id":"0","new":false},{"id":"102","section":"main","anchor_id":"0","new":false}]}}}`
	require.NoError(t, os.WriteFile(path, []byte(raw), 0o644))

	orders, err := watchorder.LoadWatchOrders(baseDir)
	require.NoError(t, err)
	require.True(t, orders["tt1234567"].ManualOrder, "load must not drop manual_order")

	require.NoError(t, watchorder.ReplaceWatchOrders(baseDir, orders))
	reloaded, err := watchorder.LoadWatchOrders(baseDir)
	require.NoError(t, err)
	require.True(t, reloaded["tt1234567"].ManualOrder, "save must keep manual_order")

	merged, _ := watchorder.MergeWatchOrderTimeline(timelineFromWatchOrder(reloaded["tt1234567"]), reloaded["tt1234567"], time.Time{})
	require.True(t, merged.ManualOrder, "a refresh must keep the manual order flag")
}

func TestWatchOrderSaveCollapsesDuplicateKeys(t *testing.T) {
	baseDir := t.TempDir()
	orders := map[string]watchorder.WatchOrderRecord{
		"al:101": {AniListID: 101, Title: "Duplicate", Items: []watchorder.WatchOrderStoredEntry{{ID: 101, Section: watchorder.WatchOrderSectionMain}}},
		"tt1234567": {
			AniListID: 101, WatchlistID: "tt1234567", Title: "Duplicate",
			Items: []watchorder.WatchOrderStoredEntry{{ID: 101, Section: watchorder.WatchOrderSectionMain}},
		},
		"tt7654321": {
			AniListID: 202, WatchlistID: "tt7654321", Title: "Other",
			Items: []watchorder.WatchOrderStoredEntry{{ID: 202, Section: watchorder.WatchOrderSectionMain}},
		},
	}
	require.NoError(t, watchorder.ReplaceWatchOrders(baseDir, orders))

	stored, err := watchorder.LoadWatchOrders(baseDir)
	require.NoError(t, err)
	require.Contains(t, stored, "tt1234567")
	require.NotContains(t, stored, "al:101", "the title-only duplicate must be dropped")
	require.Contains(t, stored, "tt7654321", "an unrelated record must survive")
}

func TestWatchOrderSaveKeepsTwoItemsOnOneFranchise(t *testing.T) {
	baseDir := t.TempDir()
	orders := map[string]watchorder.WatchOrderRecord{
		"tt1111111": {AniListID: 303, WatchlistID: "tt1111111", Title: "Show"},
		"tt2222222": {AniListID: 303, WatchlistID: "tt2222222", Title: "Show (movie link)"},
	}
	require.NoError(t, watchorder.ReplaceWatchOrders(baseDir, orders))

	stored, err := watchorder.LoadWatchOrders(baseDir)
	require.NoError(t, err)
	require.Len(t, stored, 2)
}

func TestWatchOrderRekeyDoesNotDeleteSiblingWithSameTitle(t *testing.T) {
	baseDir := t.TempDir()
	sibling := watchorder.WatchOrderRecord{AniListID: 303, WatchlistID: "tt1111111", Title: "Show", Items: []watchorder.WatchOrderStoredEntry{{ID: 303, Section: watchorder.WatchOrderSectionMain}}}
	other := watchorder.WatchOrderRecord{AniListID: 303, WatchlistID: "tt2222222", Title: "Show", Items: []watchorder.WatchOrderStoredEntry{{ID: 304, Section: watchorder.WatchOrderSectionMain}}}
	require.NoError(t, app.SaveWatchOrderRecord(baseDir, sibling))
	other.Title = "Renamed Show"
	require.NoError(t, app.SaveWatchOrderRecordMerging(baseDir, "tt1111111", other, nil))
	orders, err := watchorder.LoadWatchOrders(baseDir)
	require.NoError(t, err)
	require.Contains(t, orders, "tt1111111")
	require.Contains(t, orders, "tt2222222")
}

func TestFindWatchOrderRecordIsDeterministicAcrossDuplicateKeys(t *testing.T) {
	older := time.Date(2026, 1, 1, 0, 0, 0, 0, time.UTC)
	newer := time.Date(2026, 11, 1, 0, 0, 0, 0, time.UTC)
	orders := map[string]watchorder.WatchOrderRecord{
		"al:100": {
			AniListID: 100, Title: "Duplicate Show", LastCheckedAt: &older,
			Items: []watchorder.WatchOrderStoredEntry{
				watchorder.EntryFromNode(watchorder.WatchOrderNode{ID: 100, TitleEnglish: "Duplicate Show", Format: anilist.MediaFormatTv},
					watchorder.WatchOrderSectionMain, 0, false, ""),
			},
		},
		"tt100": {
			AniListID: 100, WatchlistID: "tt100", Title: "Duplicate Show",
			LastCheckedAt: &newer,
			Items: []watchorder.WatchOrderStoredEntry{
				watchorder.EntryFromNode(watchorder.WatchOrderNode{ID: 100, TitleEnglish: "Duplicate Show", Format: anilist.MediaFormatTv},
					watchorder.WatchOrderSectionMain, 0, false, "tt100"),
				watchorder.EntryFromNode(watchorder.WatchOrderNode{ID: 101, TitleEnglish: "Duplicate Show Season 2", Format: anilist.MediaFormatTv},
					watchorder.WatchOrderSectionMain, 0, true, ""),
			},
		},
	}
	for i := 0; i < 200; i++ {
		record, key, found := watchorder.FindWatchOrderRecord(orders, "tt100", 0, "Duplicate Show")
		require.True(t, found)
		require.Equal(t, "tt100", key, "the canonical key must win every time")
		require.Len(t, record.Items, 2)
	}

	freshest, key, found := watchorder.FindWatchOrderRecord(orders, "", 100, "Duplicate Show")
	require.True(t, found)
	require.Equal(t, "tt100", key)
	require.NotNil(t, freshest.LastCheckedAt)
	require.True(t, freshest.LastCheckedAt.Equal(newer))
}

func TestFindWatchOrderRecordDoesNotBorrowExplicitSiblingOwner(t *testing.T) {
	orders := map[string]watchorder.WatchOrderRecord{
		"tt100": {WatchlistID: "tt100", AniListID: 100, Title: "Shared Title",
			Items: []watchorder.WatchOrderStoredEntry{{ID: 100, Seen: true}}},
	}
	_, _, found := watchorder.FindWatchOrderRecord(orders, "tt200", 100, "Shared Title")
	require.False(t, found, "AniList ID and title fallback must not transfer an explicitly owned record")
	record, key, found := watchorder.FindWatchOrderRecord(orders, "tt100", 100, "Shared Title")
	require.True(t, found)
	require.Equal(t, "tt100", key)
	require.True(t, record.Items[0].Seen)
}

func TestFindWatchOrderRecordUsesStableTieBreakers(t *testing.T) {
	checked := time.Date(2026, 11, 1, 0, 0, 0, 0, time.UTC)
	orders := map[string]watchorder.WatchOrderRecord{
		"zeta": {
			Title: "Tie Show", LastCheckedAt: &checked,
			Items: []watchorder.WatchOrderStoredEntry{{ID: 1}},
		},
		"beta": {
			Title: "Tie Show", LastCheckedAt: &checked,
			Items: []watchorder.WatchOrderStoredEntry{{ID: 1}, {ID: 2}},
		},
		"alpha": {
			Title: "Tie Show", LastCheckedAt: &checked,
			Items: []watchorder.WatchOrderStoredEntry{{ID: 1}, {ID: 2}},
		},
	}
	for i := 0; i < 200; i++ {
		record, key, found := watchorder.FindWatchOrderRecord(orders, "", 0, " tie show ")
		require.True(t, found)
		require.Equal(t, "alpha", key, "equal freshness and size must resolve lexically")
		require.Len(t, record.Items, 2)
	}

	_, _, found := watchorder.FindWatchOrderRecord(orders, "", 0, "No Such Show")
	require.False(t, found)
}

func TestLoadWatchOrdersPrunesDuplicatesOnRead(t *testing.T) {
	baseDir := t.TempDir()
	raw := `{"orders":{
		"al:100":{"anilist_id":"100","title":"Duplicate Show","items":[
			{"id":"100","id_mal":"0","episodes":0,"section":"main","anchor_id":"0","new":false,
			 "title_english":"Duplicate Show","format":"TV"}]},
		"tt100":{"anilist_id":"100","watchlist_id":"tt100","title":"Duplicate Show","items":[
			{"id":"100","id_mal":"0","episodes":0,"section":"main","anchor_id":"0","new":false,
			 "title_english":"Duplicate Show","format":"TV"},
			{"id":"101","id_mal":"0","episodes":0,"section":"main","anchor_id":"0","new":false,
			 "title_english":"Duplicate Show Season 2","format":"TV"}]}}}`
	require.NoError(t, os.WriteFile(filepath.Join(baseDir, watchorder.WatchOrdersFilename), []byte(raw), 0o644))

	orders, err := watchorder.LoadWatchOrders(baseDir)
	require.NoError(t, err)
	require.Len(t, orders, 1, "one record per show")
	record, _, found := watchorder.FindWatchOrderRecord(orders, "tt100", 0, "Duplicate Show")
	require.True(t, found)
	require.Len(t, record.Items, 2)
}

func TestPruneDuplicateWatchOrdersKeepsUserState(t *testing.T) {
	older := time.Date(2026, 1, 1, 0, 0, 0, 0, time.UTC)
	newer := time.Date(2026, 11, 1, 0, 0, 0, 0, time.UTC)
	orders := map[string]watchorder.WatchOrderRecord{
		"al:100": {
			AniListID: 100, Title: "Duplicate Show", LastCheckedAt: &older,
			Overrides:   map[string]map[watchorder.WatchOrderOverrideField]string{"100": {watchorder.WatchOrderOverrideFieldSection: string(watchorder.WatchOrderSectionSideStory)}},
			ManualOrder: true,
			Items: []watchorder.WatchOrderStoredEntry{
				{ID: 100, Section: watchorder.WatchOrderSectionMain, Seen: true, LinkedWatchlistID: "tt_link"},
				{ID: 103, Section: watchorder.WatchOrderSectionMain, Seen: true},
			},
		},
		"tt100": {
			AniListID: 100, WatchlistID: "tt100", Title: "Duplicate Show",
			LastCheckedAt: &newer,
			Items: []watchorder.WatchOrderStoredEntry{
				{ID: 100, Section: watchorder.WatchOrderSectionMain},
				{ID: 101, Section: watchorder.WatchOrderSectionMain},
			},
		},
	}

	pruned, err := watchorder.PruneDuplicateWatchOrders(orders)
	require.NoError(t, err)
	require.Len(t, pruned, 1)
	record := pruned["tt100"]
	require.NotNil(t, record.LastCheckedAt)
	require.True(t, record.LastCheckedAt.Equal(newer), "the freshest refresh is the base")
	require.True(t, record.ManualOrder, "manual_order must survive the merge")
	require.Equal(t, string(watchorder.WatchOrderSectionSideStory), record.Overrides["100"][watchorder.WatchOrderOverrideFieldSection], "overrides must survive the merge")
	byID := map[uint64]watchorder.WatchOrderStoredEntry{}
	for _, entry := range record.Items {
		byID[uint64(entry.ID)] = entry
	}
	require.True(t, byID[100].Seen, "a seen flag must survive the merge")
	require.Equal(t, "tt_link", byID[100].LinkedWatchlistID)
	require.Contains(t, byID, uint64(103), "a row that only the duplicate lists keeps its seen mark")
	require.Contains(t, byID, uint64(101))
	order := make([]uint64, 0, len(record.Items))
	for _, entry := range record.Items {
		order = append(order, uint64(entry.ID))
	}
	require.Equal(t, []uint64{100, 103, 101}, order, "the manual relative order remains first")
}

func TestWatchOrdersLockPath(t *testing.T) {
	baseDir := t.TempDir()
	lockPath := watchorder.WatchOrdersLockPath(baseDir)
	require.Equal(t, filepath.Join(baseDir, watchorder.WatchOrdersFilename+".lock"), lockPath)

	require.NoError(t, app.SaveWatchOrderRecord(baseDir, watchorder.WatchOrderRecord{
		AniListID: 1, WatchlistID: "tt_lock", Title: "Lock Show",
		Items: []watchorder.WatchOrderStoredEntry{
			watchorder.EntryFromNode(watchorder.WatchOrderNode{ID: 1, TitleEnglish: "Lock Show", Format: anilist.MediaFormatTv},
				watchorder.WatchOrderSectionMain, 0, false, "tt_lock"),
		},
	}))
	require.FileExists(t, lockPath, "the lock file must exist beside the orders")

	// The save released it, so another writer takes it immediately.
	release, err := filelock.TryLockPaths(lockPath)
	require.NoError(t, err)
	release()
}

func TestWatchOrderSavePreservesInvalidFile(t *testing.T) {
	for _, test := range []struct {
		name string
		data []byte
	}{
		{name: "malformed JSON", data: []byte(`{"orders":`)},
		{name: "missing orders object", data: []byte(`{"other":{}}`)},
		{name: "orders is not an object", data: []byte(`{"orders":[]}`)},
	} {
		t.Run(test.name, func(t *testing.T) {
			baseDir := t.TempDir()
			path := watchorder.WatchOrdersFilePath(baseDir)
			require.NoError(t, os.WriteFile(path, test.data, 0o600))

			_, err := watchorder.LoadWatchOrders(baseDir)
			require.Error(t, err)
			err = app.SaveWatchOrderRecord(baseDir, watchorder.WatchOrderRecord{
				WatchlistID: "tt_recovery",
				Items:       []watchorder.WatchOrderStoredEntry{{ID: 1}},
			})
			require.Error(t, err)
			saved, err := os.ReadFile(path)
			require.NoError(t, err)
			require.Equal(t, test.data, saved, "a failed decode must never replace the source file")
		})
	}
}

func TestWatchOrderSaveFailsClosedWhenLockCannotBeAcquired(t *testing.T) {
	if runtime.GOOS != "linux" {
		t.Skip("the shared writer lock uses flock on Linux")
	}
	baseDir := t.TempDir()
	path := watchorder.WatchOrdersFilePath(baseDir)
	original := []byte("{\"orders\":{}}\n")
	require.NoError(t, os.WriteFile(path, original, 0o600))
	require.NoError(t, os.Mkdir(watchorder.WatchOrdersLockPath(baseDir), 0o700))

	err := app.SaveWatchOrderRecord(baseDir, watchorder.WatchOrderRecord{
		WatchlistID: "tt_unsynced",
		Items:       []watchorder.WatchOrderStoredEntry{{ID: 2}},
	})
	require.Error(t, err)
	saved, err := os.ReadFile(path)
	require.NoError(t, err)
	require.Equal(t, original, saved, "a save without the cross-process lock must not write")
}

func TestConcurrentWatchOrderSavesKeepEveryRecord(t *testing.T) {
	baseDir := t.TempDir()

	const count = 8
	var wg sync.WaitGroup
	for i := range count {
		id := fmt.Sprintf("tt%07d", 5000000+i)
		wg.Add(1)
		go func() {
			defer wg.Done()
			require.NoError(t, app.SaveWatchOrderRecord(baseDir, watchorder.WatchOrderRecord{
				AniListID:   watchorder.FlexUint64(9000 + i),
				WatchlistID: id,
				Title:       fmt.Sprintf("Concurrent %d", i),
				Items: []watchorder.WatchOrderStoredEntry{
					watchorder.EntryFromNode(watchorder.WatchOrderNode{ID: uint64(9000 + i), TitleEnglish: id, Format: anilist.MediaFormatTv},
						watchorder.WatchOrderSectionMain, 0, false, id),
				},
			}))
		}()
	}
	wg.Wait()

	orders, err := watchorder.LoadWatchOrders(baseDir)
	require.NoError(t, err)
	require.Len(t, orders, count, "every concurrent save must keep its record")
	for i := range count {
		id := fmt.Sprintf("tt%07d", 5000000+i)
		record, _, found := watchorder.FindWatchOrderRecord(orders, id, 0, "")
		require.True(t, found, "record %s was lost", id)
		require.Equal(t, id, record.WatchlistID)
	}
}

func TestSaveWatchOrderRecordMergingSeesTheStoredRecord(t *testing.T) {
	baseDir := t.TempDir()
	stored := watchorder.WatchOrderRecord{
		AniListID: 77, WatchlistID: "tt_merge", Title: "Merge Show",
		Overrides:     map[string]map[watchorder.WatchOrderOverrideField]string{"78": {watchorder.WatchOrderOverrideFieldIgnored: "true"}},
		ManualOrder:   true,
		LastCheckedAt: ptr(time.Date(2026, 11, 1, 0, 0, 0, 0, time.UTC)),
		Items: []watchorder.WatchOrderStoredEntry{
			watchorder.EntryFromNode(watchorder.WatchOrderNode{ID: 77, TitleEnglish: "Merge Show", Format: anilist.MediaFormatTv},
				watchorder.WatchOrderSectionMain, 0, false, "tt_merge"),
		},
	}
	require.NoError(t, app.SaveWatchOrderRecordReplacing(baseDir, "", stored))

	// An incoming record without overrides keeps the stored ones across the merge.
	incoming := stored
	incoming.Overrides = nil
	incoming.ManualOrder = false
	seenStored := false
	require.NoError(t, app.SaveWatchOrderRecordMerging(baseDir, "", incoming,
		func(current watchorder.WatchOrderRecord, found bool) watchorder.WatchOrderRecord {
			seenStored = found && current.Overrides != nil
			incoming.Overrides = current.Overrides
			incoming.ManualOrder = current.ManualOrder
			return incoming
		}))
	require.True(t, seenStored)

	saved, _, found := watchorder.FindWatchOrderRecord(LoadWatchOrdersOrFail(t, baseDir), "tt_merge", 0, "")
	require.True(t, found)
	require.Equal(t, "true", saved.Overrides["78"][watchorder.WatchOrderOverrideFieldIgnored])
	require.True(t, saved.ManualOrder)
}

func TestSaveWatchOrderRecordDoesNotInheritASiblingItemsOverrides(t *testing.T) {
	baseDir := t.TempDir()
	sibling := watchorder.WatchOrderRecord{
		AniListID: 920101, WatchlistID: "test:series-a", Title: "Franchise",
		Overrides:   map[string]map[watchorder.WatchOrderOverrideField]string{"54001": {watchorder.WatchOrderOverrideFieldIgnored: "true"}},
		ManualOrder: true,
		Items: []watchorder.WatchOrderStoredEntry{
			watchorder.EntryFromNode(watchorder.WatchOrderNode{ID: 54001, TitleEnglish: "Franchise", Format: anilist.MediaFormatTv},
				watchorder.WatchOrderSectionMain, 0, false, "test:series-a"),
		},
	}
	require.NoError(t, app.SaveWatchOrderRecordReplacing(baseDir, "", sibling))

	incoming := watchorder.WatchOrderRecord{
		AniListID: 920101, WatchlistID: "test:series-b", Title: "Franchise",
		Items: []watchorder.WatchOrderStoredEntry{
			watchorder.EntryFromNode(watchorder.WatchOrderNode{ID: 108465, TitleEnglish: "Franchise Season 2", Format: anilist.MediaFormatTv},
				watchorder.WatchOrderSectionMain, 0, false, "test:series-b"),
		},
	}
	storedSeen := false
	require.NoError(t, app.SaveWatchOrderRecordMerging(baseDir, "", incoming,
		func(stored watchorder.WatchOrderRecord, found bool) watchorder.WatchOrderRecord {
			storedSeen = found
			if found {
				incoming.Overrides = stored.Overrides
				incoming.ManualOrder = stored.ManualOrder
			}
			return incoming
		}))
	require.False(t, storedSeen, "a sibling item is not the stored record")

	orders := LoadWatchOrdersOrFail(t, baseDir)
	fresh, _, found := watchorder.FindWatchOrderRecord(orders, "test:series-b", 0, "")
	require.True(t, found)
	require.Empty(t, fresh.Overrides, "the new item has no overrides of its own")
	require.False(t, fresh.ManualOrder)

	original, _, found := watchorder.FindWatchOrderRecord(orders, "test:series-a", 0, "Franchise")
	require.True(t, found)
	require.Equal(t, "true", original.Overrides["54001"][watchorder.WatchOrderOverrideFieldIgnored])
	require.True(t, original.ManualOrder)
}

func TestAnimeWatchOrderScanProjectionKeepsClassificationAndIsolation(t *testing.T) {
	setupEventStoreTest(t)
	tags := []string{"anime"}
	storage.SaveItem(core.MediaItem{
		ID: "tt_scan_projection", Title: "Anime Scan Projection", Type: core.MediaTypeTV,
		Tags: &tags, Notes: ptr("large personal note"), Synopsis: ptr("large provider synopsis"),
	})

	items := storage.LoadAnimeWatchOrderScanItems()
	require.Len(t, items, 1)
	require.Equal(t, "tt_scan_projection", items[0].ID)
	require.True(t, items[0].IsTV())
	require.True(t, watchorder.IsAnimeItem(items[0], map[string]watchorder.WatchOrderRecord{}),
		"the scan projection must retain the fields used to classify anime")
	require.Nil(t, items[0].Notes)
	require.Nil(t, items[0].Synopsis)
	(*items[0].Tags)[0] = "changed"
	require.Equal(t, "anime", (*storage.GetItem("tt_scan_projection").Tags)[0],
		"returned candidates must not alias mutable store slices")
}

func LoadWatchOrdersOrFail(t *testing.T, baseDir string) map[string]watchorder.WatchOrderRecord {
	t.Helper()
	orders, err := watchorder.LoadWatchOrders(baseDir)
	require.NoError(t, err)
	return orders
}
