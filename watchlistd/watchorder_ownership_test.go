package watchlist

import (
	"context"
	"encoding/json/v2"
	"os"
	"strings"
	"sync"
	"testing"
	"time"

	"github.com/actions-bot-builder/dotfiles/watchlistd/anilist"
	app "github.com/actions-bot-builder/dotfiles/watchlistd/app"
	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	storage "github.com/actions-bot-builder/dotfiles/watchlistd/storage"
	watchorder "github.com/actions-bot-builder/dotfiles/watchlistd/watchorder"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
	"github.com/samber/lo"
	"github.com/stretchr/testify/require"
)

func setEntryWatched(t *testing.T, watchlistID string, entryID int64, watched bool) watchlistapi.SetWatchOrderEntryWatchedResponseObject {
	t.Helper()
	response, err := (&app.WatchlistServer{}).SetWatchOrderEntryWatched(
		context.Background(),
		watchlistapi.SetWatchOrderEntryWatchedRequestObject{
			Id:      watchlistID,
			EntryId: entryID,
			Body:    &watchlistapi.SetWatchOrderEntryWatchedInput{Watched: watched},
		})
	require.NoError(t, err)
	return response
}

func TestWatchedUnlinkedRowLeavesFranchiseAlone(t *testing.T) {
	setupEventStoreTest(t)
	progress, total := uint32(0), uint32(1)
	require.True(t, storage.AddOrUpdateItem(context.Background(), core.CreateItemPayload{
		ID: "tt9100001", Type: core.MediaTypeTV, Title: "Parent Show",
		Progress: &progress, TotalUnits: &total,
	}))
	require.NoError(t, app.SaveWatchOrderRecord(core.GetBaseDir(), watchorder.WatchOrderRecord{
		AniListID: 900, WatchlistID: "tt9100001", Title: "Parent Show",
		Overrides: map[string]map[watchorder.WatchOrderOverrideField]string{"902": {watchorder.WatchOrderOverrideFieldLinkedWatchlistID: ""}},
		Items: []watchorder.WatchOrderStoredEntry{
			{ID: 901, TitleEnglish: "Parent Show", Format: anilist.MediaFormatTv, StartDate: "2020-01-01", Section: watchorder.WatchOrderSectionMain},
			{ID: 902, TitleEnglish: "Unlinked Movie", Format: anilist.MediaFormatMovie, StartDate: "2021-01-01", Section: watchorder.WatchOrderSectionSideStory},
		},
	}))

	response := setEntryWatched(t, "tt9100001", 902, true)
	require.IsType(t, watchlistapi.SetWatchOrderEntryWatched200JSONResponse{}, response)

	parent := storage.GetItem("tt9100001")
	require.NotNil(t, parent)
	require.Equal(t, uint32(0), lo.FromPtr(parent.Progress),
		"an unlinked row must not advance the parent's progress")
	require.Nil(t, parent.CompletedAt, "an unlinked row must not complete the parent")

	stored, _, found := watchorder.FindWatchOrderRecord(LoadWatchOrdersOrFail(t, core.GetBaseDir()), "tt9100001", 0, "")
	require.True(t, found)
	require.True(t, stored.Items[1].Seen)
}

// The linked item's type decides how a row is marked, not the AniList format:
// an OVA row may stand for a movie, and a MOVIE row may stand for a series.
func TestWatchedRowFollowsLinkedItemTypeNotAniListFormat(t *testing.T) {
	setupEventStoreTest(t)
	total := uint32(2)
	require.True(t, storage.AddOrUpdateItem(context.Background(), core.CreateItemPayload{
		ID: "tt9200001", Type: core.MediaTypeMovie, Title: "Side Movie",
	}))
	require.True(t, storage.AddOrUpdateItem(context.Background(), core.CreateItemPayload{
		ID: "tt9200002", Type: core.MediaTypeTV, Title: "Show", TotalUnits: &total,
	}))
	require.NoError(t, app.SaveWatchOrderRecord(core.GetBaseDir(), watchorder.WatchOrderRecord{
		AniListID: 950, WatchlistID: "tt9200002", Title: "Show",
		Overrides: map[string]map[watchorder.WatchOrderOverrideField]string{"952": {watchorder.WatchOrderOverrideFieldLinkedWatchlistID: "tt9200002"}},
		Items: []watchorder.WatchOrderStoredEntry{
			{ID: 951, TitleEnglish: "Side Movie", Format: anilist.MediaFormatOva, StartDate: "2020-01-01", Section: watchorder.WatchOrderSectionSideStory},
			{ID: 952, TitleEnglish: "Show", Format: anilist.MediaFormatMovie, StartDate: "2021-01-01", Section: watchorder.WatchOrderSectionSideStory},
		},
	}))

	response := setEntryWatched(t, "tt9200002", 951, true)
	updated, ok := response.(watchlistapi.SetWatchOrderEntryWatched200JSONResponse)
	require.True(t, ok)
	require.NotNil(t, storage.GetItem("tt9200001").CompletedAt,
		"an OVA row linked to a movie must complete the movie")
	require.Equal(t, watchlistapi.WatchOrderStoredEntryStatusStateWatched,
		*(*updated.Items)[0].StatusState)

	setEntryWatched(t, "tt9200002", 952, true)
	require.Nil(t, storage.GetItem("tt9200002").CompletedAt,
		"a MOVIE row linked to a series must not complete the series")
}

func TestWatchedReadingRowKeepsItsOwnUnits(t *testing.T) {
	setupEventStoreTest(t)
	total := uint32(2)
	require.True(t, storage.AddOrUpdateItem(context.Background(), core.CreateItemPayload{
		ID: "tt9100002", Type: core.MediaTypeTV, Title: "Anime Show", TotalUnits: &total,
	}))
	chapters := uint32(80)
	require.True(t, storage.AddOrUpdateItem(context.Background(), core.CreateItemPayload{
		ID: "al:manga:30013", Type: core.MediaTypeManga, Title: "Anime Show", TotalUnits: &chapters,
	}))
	require.NoError(t, app.SaveWatchOrderRecord(core.GetBaseDir(), watchorder.WatchOrderRecord{
		AniListID: 901, WatchlistID: "tt9100002", Title: "Anime Show",
		Items: []watchorder.WatchOrderStoredEntry{
			{ID: 1001, TitleEnglish: "Anime Show", Format: anilist.MediaFormatTv, StartDate: "2020-01-01", Section: watchorder.WatchOrderSectionMain},
			{ID: 1002, TitleEnglish: "Anime Show", Format: anilist.MediaFormatManga, Section: watchorder.WatchOrderSectionReading, LinkedWatchlistID: "al:manga:30013"},
		},
	}))

	response := setEntryWatched(t, "tt9100002", 1002, true)
	updated, ok := response.(watchlistapi.SetWatchOrderEntryWatched200JSONResponse)
	require.True(t, ok)

	manga := storage.GetItem("al:manga:30013")
	require.NotNil(t, manga)
	require.Equal(t, uint32(80), *manga.TotalUnits, "the anime's season count must not replace chapters")
	require.Equal(t, watchlistapi.WatchOrderStoredEntryStatusStateWatched, *(*updated.Items)[1].StatusState)
}

func TestWatchedSeasonRaisesProgressAtomically(t *testing.T) {
	setupEventStoreTest(t)
	total := uint32(3)
	require.True(t, storage.AddOrUpdateItem(context.Background(), core.CreateItemPayload{
		ID: "tt9100003", Type: core.MediaTypeTV, Title: "Season Show", TotalUnits: &total,
	}))
	require.NoError(t, app.SaveWatchOrderRecord(core.GetBaseDir(), watchorder.WatchOrderRecord{
		AniListID: 902, WatchlistID: "tt9100003", Title: "Season Show",
		Items: []watchorder.WatchOrderStoredEntry{
			{ID: 1101, TitleEnglish: "Season Show", Format: anilist.MediaFormatTv, StartDate: "2020-01-01", Section: watchorder.WatchOrderSectionMain},
			{ID: 1102, TitleEnglish: "Season Show Season 2", Format: anilist.MediaFormatTv, StartDate: "2021-01-01", Section: watchorder.WatchOrderSectionMain},
		},
	}))

	setEntryWatched(t, "tt9100003", 1102, true)
	require.Equal(t, uint32(2), *storage.GetItem("tt9100003").Progress)

	setEntryWatched(t, "tt9100003", 1102, false)
	item := storage.GetItem("tt9100003")
	require.NotNil(t, item.Progress)
	require.Equal(t, uint32(1), *item.Progress)
	require.Nil(t, item.CompletedAt)
}

func TestConcurrentSeasonMarksKeepTheHighest(t *testing.T) {
	setupEventStoreTest(t)
	total := uint32(3)
	require.True(t, storage.AddOrUpdateItem(context.Background(), core.CreateItemPayload{
		ID: "tt9100010", Type: core.MediaTypeTV, Title: "Parallel Show", TotalUnits: &total,
	}))
	require.NoError(t, app.SaveWatchOrderRecord(core.GetBaseDir(), watchorder.WatchOrderRecord{
		AniListID: 908, WatchlistID: "tt9100010", Title: "Parallel Show",
		Items: []watchorder.WatchOrderStoredEntry{
			{ID: 1901, TitleEnglish: "Parallel Show", Format: anilist.MediaFormatTv, StartDate: "2020-01-01", Section: watchorder.WatchOrderSectionMain},
			{ID: 1902, TitleEnglish: "Parallel Show Season 2", Format: anilist.MediaFormatTv, StartDate: "2021-01-01", Section: watchorder.WatchOrderSectionMain},
			{ID: 1903, TitleEnglish: "Parallel Show Season 3", Format: anilist.MediaFormatTv, StartDate: "2022-01-01", Section: watchorder.WatchOrderSectionMain},
		},
	}))

	var wait sync.WaitGroup
	for _, entryID := range []int64{1903, 1902} {
		wait.Add(1)
		go func() {
			defer wait.Done()
			setEntryWatched(t, "tt9100010", entryID, true)
		}()
	}
	wait.Wait()
	require.Equal(t, uint32(3), lo.FromPtr(storage.GetItem("tt9100010").Progress))
}

func TestPatchWatchOrderRecomputesSeasonsAndOwnerCount(t *testing.T) {
	setupEventStoreTest(t)
	total := uint32(2)
	require.True(t, storage.AddOrUpdateItem(context.Background(), core.CreateItemPayload{
		ID: "tt9100004", Type: core.MediaTypeTV, Title: "Override Show", TotalUnits: &total,
	}))
	require.NoError(t, app.SaveWatchOrderRecord(core.GetBaseDir(), watchorder.WatchOrderRecord{
		AniListID: 903, WatchlistID: "tt9100004", Title: "Override Show",
		Items: []watchorder.WatchOrderStoredEntry{
			{ID: 1201, TitleEnglish: "Override Show", Format: anilist.MediaFormatTv, StartDate: "2020-01-01", Section: watchorder.WatchOrderSectionMain},
			{ID: 1202, TitleEnglish: "Override Show Season 2", Format: anilist.MediaFormatTv, StartDate: "2021-01-01", Section: watchorder.WatchOrderSectionMain},
		},
	}))
	server := &app.WatchlistServer{}
	patch := func(field watchlistapi.WatchOrderPatchInputField, value string) watchlistapi.PatchWatchOrderResponseObject {
		entryID := int64(1202)
		response, err := server.PatchWatchOrder(context.Background(), watchlistapi.PatchWatchOrderRequestObject{
			Body: &watchlistapi.WatchOrderPatchInput{
				WatchlistId: "tt9100004", EntryId: &entryID, Field: &field, Value: &value,
			},
		})
		require.NoError(t, err)
		return response
	}

	response := patch(watchlistapi.WatchOrderPatchInputFieldFormat, "MOVIE")
	updated, ok := response.(watchlistapi.PatchWatchOrder200JSONResponse)
	require.True(t, ok, "expected a successful format patch, got %T", response)
	require.Equal(t, 0, *(*updated.Items)[1].Season, "a movie override must leave season numbering")
	require.Equal(t, 1, *updated.AiredUnits)
	require.Equal(t, uint32(1), *storage.GetItem("tt9100004").TotalUnits, "PATCH must repair the owner count")

	field := watchlistapi.WatchOrderPatchInputFieldIgnored
	entryID := int64(1202)
	response, err := server.PatchWatchOrder(context.Background(), watchlistapi.PatchWatchOrderRequestObject{
		Body: &watchlistapi.WatchOrderPatchInput{
			WatchlistId: "tt9100004", EntryId: &entryID, Field: &field, Value: ptr("true"),
		},
	})
	require.NoError(t, err)
	updated, ok = response.(watchlistapi.PatchWatchOrder200JSONResponse)
	require.True(t, ok)
	require.Equal(t, 1, *updated.AiredUnits)
	require.Equal(t, uint32(1), *storage.GetItem("tt9100004").TotalUnits)
}

// An unreadable watch_orders.json is a storage failure, not a malformed patch:
// only a retryable status keeps a client from discarding the edit.
func TestPatchWatchOrderReportsStorageFailureAsRetryable(t *testing.T) {
	setupEventStoreTest(t)
	// A directory where the file belongs makes every read of it fail.
	require.NoError(t, os.Mkdir(watchorder.WatchOrdersFilePath(core.GetBaseDir()), 0o755))

	entryID := int64(1301)
	field := watchlistapi.WatchOrderPatchInputFieldFormat
	response, err := (&app.WatchlistServer{}).PatchWatchOrder(context.Background(), watchlistapi.PatchWatchOrderRequestObject{
		Body: &watchlistapi.WatchOrderPatchInput{
			WatchlistId: "tt9100007", EntryId: &entryID, Field: &field, Value: ptr("TV"),
		},
	})
	require.NoError(t, err)
	failure, ok := response.(watchlistapi.PatchWatchOrder500JSONResponse)
	require.True(t, ok, "expected a retryable 500, got %T", response)
	require.Equal(t, string(core.ApiErrorWatchOrderReadFailed), failure.Code)
}

func TestPatchWatchOrderRejectsUnknownSection(t *testing.T) {
	setupEventStoreTest(t)
	require.NoError(t, app.SaveWatchOrderRecord(core.GetBaseDir(), watchorder.WatchOrderRecord{
		WatchlistID: "tt9100005", Title: "Section Show",
		Items: []watchorder.WatchOrderStoredEntry{{ID: 1301, Section: watchorder.WatchOrderSectionMain, Format: anilist.MediaFormatTv}},
	}))
	entryID := int64(1301)
	field := watchlistapi.WatchOrderPatchInputFieldSection
	response, err := (&app.WatchlistServer{}).PatchWatchOrder(context.Background(), watchlistapi.PatchWatchOrderRequestObject{
		Body: &watchlistapi.WatchOrderPatchInput{
			WatchlistId: "tt9100005", EntryId: &entryID, Field: &field, Value: ptr("invalid-section"),
		},
	})
	require.NoError(t, err)
	require.IsType(t, watchlistapi.PatchWatchOrder400JSONResponse{}, response)
}

func TestWatchOrderViewKeepsFutureSeasonUnwatched(t *testing.T) {
	setupEventStoreTest(t)
	progress, total := uint32(1), uint32(1)
	require.True(t, storage.AddOrUpdateItem(context.Background(), core.CreateItemPayload{
		ID: "tt9100006", Type: core.MediaTypeTV, Title: "Future Show",
		Progress: &progress, TotalUnits: &total,
	}))
	record := watchorder.WatchOrderRecord{
		AniListID: 905, WatchlistID: "tt9100006", Title: "Future Show",
		Items: []watchorder.WatchOrderStoredEntry{
			{ID: 1401, TitleEnglish: "Future Show", Format: anilist.MediaFormatTv, StartDate: "2020-01-01", Status: anilist.MediaStatusFinished, Section: watchorder.WatchOrderSectionMain},
			{ID: 1402, TitleEnglish: "Future Show Season 2", Format: anilist.MediaFormatTv, StartDate: "2099-01-01", Status: anilist.MediaStatusNotYetReleased, Section: watchorder.WatchOrderSectionMain},
		},
	}
	view := watchorder.ApiWatchOrderView(record)
	require.False(t, *(*view.Items)[1].SeasonStarted)
	require.Equal(t, watchlistapi.WatchOrderStoredEntryStatusStateNotStarted, *(*view.Items)[1].StatusState)
	require.Equal(t, watchlistapi.WatchOrderStoredEntryStatusStateWatched, *(*view.Items)[0].StatusState)
}

func TestWatchOrderViewBadgesUseTheWatchedMark(t *testing.T) {
	setupEventStoreTest(t)
	progress, total := uint32(1), uint32(2)
	require.True(t, storage.AddOrUpdateItem(context.Background(), core.CreateItemPayload{
		ID: "tt9100007", Type: core.MediaTypeTV, Title: "Badge Show",
		Progress: &progress, TotalUnits: &total,
	}))
	item := storage.GetItem("tt9100007")
	markedAt := time.Date(2024, 1, 1, 0, 0, 0, 0, time.UTC)
	item.ProgressUpdatedAt = &markedAt
	storage.SaveItem(*item)

	record := watchorder.WatchOrderRecord{
		AniListID: 906, WatchlistID: "tt9100007", Title: "Badge Show",
		Items: []watchorder.WatchOrderStoredEntry{
			{ID: 1501, TitleEnglish: "Back Catalogue Movie", Format: anilist.MediaFormatMovie, StartDate: "2020-01-01", IsNew: true, Section: watchorder.WatchOrderSectionSideStory},
			{ID: 1502, TitleEnglish: "New OVA", Format: anilist.MediaFormatOva, StartDate: "2024-06-01", IsNew: true, Section: watchorder.WatchOrderSectionSideStory},
		},
	}
	view := watchorder.ApiWatchOrderView(record)
	require.False(t, *(*view.Items)[0].ReleasedAfterMark)
	require.False(t, *(*view.Items)[0].IsNewBadge)
	require.True(t, *(*view.Items)[1].ReleasedAfterMark)
	require.True(t, *(*view.Items)[1].IsNewBadge)
}

func TestWatchOrderViewReportsPredecessorsPerRow(t *testing.T) {
	setupEventStoreTest(t)
	record := watchorder.WatchOrderRecord{
		AniListID: 907, WatchlistID: "tt9100008", Title: "Order Show",
		Items: []watchorder.WatchOrderStoredEntry{
			{ID: 1601, TitleEnglish: "Order Show", Format: anilist.MediaFormatTv, StartDate: "2020-01-01", Section: watchorder.WatchOrderSectionMain},
			{ID: 1602, TitleEnglish: "Order Show Season 2", Format: anilist.MediaFormatTv, StartDate: "2021-01-01", Section: watchorder.WatchOrderSectionMain},
			{ID: 1603, TitleEnglish: "Order Show Season 3", Format: anilist.MediaFormatTv, StartDate: "2022-01-01", Section: watchorder.WatchOrderSectionMain},
		},
	}
	view := watchorder.ApiWatchOrderRecord(record)
	require.Empty(t, *(*view.Items)[0].MissingEarlier)
	require.Equal(t, []string{"Order Show"}, *(*view.Items)[1].MissingEarlier)
	require.Equal(t, []string{"Order Show", "Order Show Season 2"}, *(*view.Items)[2].MissingEarlier)
}

func TestWatchOrderResponseOverridesIsAlwaysAnObject(t *testing.T) {
	setupEventStoreTest(t)
	view := watchorder.ApiWatchOrderRecord(watchorder.WatchOrderRecord{Title: "Empty", Items: []watchorder.WatchOrderStoredEntry{{ID: 1701, Format: anilist.MediaFormatTv}}})
	require.NotNil(t, view.Overrides)
	body, err := json.Marshal(view)
	require.NoError(t, err)
	require.NotContains(t, string(body), `"overrides":null`)
	require.NotContains(t, string(body), `"missing_earlier":null`)
}

func TestRevisionDecoratorMatchesItemHeaders(t *testing.T) {
	setupEventStoreTest(t)
	require.NoError(t, app.SaveWatchOrderRecord(core.GetBaseDir(), watchorder.WatchOrderRecord{
		WatchlistID: "tt9100009", Title: "Revision Show",
		Items: []watchorder.WatchOrderStoredEntry{{ID: 1801, Format: anilist.MediaFormatTv, Section: watchorder.WatchOrderSectionMain}},
	}))
	server := &app.WatchlistServer{ItemRatings: newTestItemRatingsCache(t)}
	revisionResponse, err := server.GetRevision(context.Background(), watchlistapi.GetRevisionRequestObject{})
	require.NoError(t, err)
	revision := revisionResponse.(watchlistapi.GetRevision200JSONResponse).Revision

	itemsResponse, err := server.ListItems(context.Background(), watchlistapi.ListItemsRequestObject{})
	require.NoError(t, err)
	header := *itemsResponse.(watchlistapi.ListItems200JSONResponse).Headers.XWatchlistRevision
	require.Equal(t, revision, header)
	require.True(t, strings.Contains(revision, ":"), "the watch-order digest must be part of every revision")
}
