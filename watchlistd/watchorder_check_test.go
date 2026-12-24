package watchlist

import (
	"context"
	"errors"
	"fmt"
	"net/http"
	"os"
	"path/filepath"
	"sync"
	"sync/atomic"
	"testing"
	"time"

	"github.com/actions-bot-builder/dotfiles/watchlistd/anilist"
	app "github.com/actions-bot-builder/dotfiles/watchlistd/app"
	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	storage "github.com/actions-bot-builder/dotfiles/watchlistd/storage"
	watchorder "github.com/actions-bot-builder/dotfiles/watchlistd/watchorder"
	"github.com/samber/lo"
	"github.com/stretchr/testify/require"
)

func TestWatchOrderRefreshReturnsItemPersistenceFailure(t *testing.T) {
	store := setupEventStoreTest(t)
	const id = "tt7000092"
	storage.SaveItem(core.MediaItem{ID: id, Type: core.MediaTypeTV, Title: "Refresh persistence"})
	core.SetEventStore(&patchFailureStore{JSONLStore: store, appendErr: errors.New("journal write failed")})

	item := core.MediaItem{ID: id, Type: core.MediaTypeTV, Title: "Refresh persistence", Status: statusPtr(core.MediaStatusRunning)}
	err := watchorder.PersistWatchOrderRefresh(context.Background(), &item, core.MediaItem{ID: id, Type: core.MediaTypeTV, Title: item.Title})
	require.ErrorContains(t, err, "persist season premiere state")
}

func TestAnimeWatchOrderServerFailureDoesNotThrottleRetry(t *testing.T) {
	baseDir := useEventStoreStorage(t)
	const id = "tt7000093"
	item := core.MediaItem{ID: id, Type: core.MediaTypeTV, Title: "Retry AniList", Tags: new([]string{core.AnimeTag})}
	storage.SaveItem(item)
	record := watchorder.WatchOrderRecord{
		AniListID: 1, WatchlistID: id, Title: item.Title,
		Items: []watchorder.WatchOrderStoredEntry{{ID: 1, TitleEnglish: item.Title, Section: watchorder.WatchOrderSectionMain}},
	}
	require.NoError(t, app.SaveWatchOrderRecord(baseDir, record))
	orders, err := watchorder.LoadWatchOrders(baseDir)
	require.NoError(t, err)
	lookup := watchorder.ResolveWatchOrderLookup(&item, orders)
	_, alreadyChecked := core.GetAnimeWatchOrderChecked(lookup.Key)
	require.False(t, alreadyChecked)

	server := stubAniListServer(t, func(string, uint64, string) (int, string) {
		return http.StatusInternalServerError, `{}`
	})
	client := watchorder.NewAniListClient(server.URL, server.Client())
	_, _, err = watchorder.CheckAnimeWatchOrderWithOrders(context.Background(), baseDir, client, &item, true, orders)
	require.Error(t, err)
	_, checked := core.GetAnimeWatchOrderChecked(lookup.Key)
	require.False(t, checked,
		"transient provider failures must leave the title eligible for the next sweep")
}

func TestCheckAnimeWatchOrderEnforcesIntervalAndMarksMainShowPrio1(t *testing.T) {
	baseDir := useEventStoreStorage(t)

	tags := []string{core.AnimeTag}
	storage.SaveItem(core.MediaItem{
		ID:         "tt990001",
		Title:      "Example Anime",
		Type:       core.MediaTypeTV,
		Tags:       &tags,
		TotalUnits: ptr(uint32(1)),
		Progress:   ptr(uint32(1)),
		AddedAt:    time.Now().UTC(),
	})

	require.NoError(t, app.SaveWatchOrderRecord(baseDir, watchorder.WatchOrderRecord{
		AniListID:   900001,
		WatchlistID: "tt990001",
		Title:       "Example Anime",
		Items: []watchorder.WatchOrderStoredEntry{
			watchorder.EntryFromNode(watchorder.WatchOrderNode{ID: 900001, TitleEnglish: "Example Anime", Format: anilist.MediaFormatTv, StartDate: "2024-01-07"}, watchorder.WatchOrderSectionMain, 0, false, "tt990001"),
		},
	}))

	server := stubAniListServer(t, func(op string, _ uint64, _ string) (int, string) {
		switch op {
		case "SearchAnime":
			return 0, `{"data":{"Page":{"media":[{"id":900001,"idMal":900004,"siteUrl":"https://anilist.co/anime/900001","title":{"romaji":"Example Anime","english":"Example Anime"}}]}}}`
		case "MediaRelations":
			return 0, `{"data":{"Media":{"id":900001,"idMal":900004,"siteUrl":"https://anilist.co/anime/900001","title":{"romaji":"Example Anime","english":"Example Anime"},"format":"TV","episodes":12,"status":"FINISHED","startDate":{"year":2024,"month":1,"day":7},"coverImage":{"large":"https://img.test/sl.jpg"},"relations":{"edges":[{"relationType":"SEQUEL","node":{"id":900002,"idMal":900005,"siteUrl":"https://anilist.co/anime/900002","title":{"romaji":"Example Anime Season 2","english":"Example Anime Season 2: Arise from the Shadow"},"format":"TV","episodes":13,"status":"NOT_YET_RELEASED","startDate":{"year":2099,"month":12,"day":15},"coverImage":{"large":"https://img.test/sl2.jpg"}}}]}}}}`
		default:
			return 0, `{}`
		}
	})

	client := watchorder.NewAniListClient(server.URL, server.Client())
	item := storage.GetItem("tt990001")
	require.NotNil(t, item)

	updated, hasNewMain, err := watchorder.CheckAnimeWatchOrder(context.Background(), baseDir, client, item, false)
	require.NoError(t, err)
	require.True(t, updated)
	require.True(t, hasNewMain)

	refreshed := storage.GetItem("tt990001")
	require.NotNil(t, refreshed)
	require.NotNil(t, refreshed.NextReleaseDate)
	require.Equal(t, "2099-12-15", *refreshed.NextReleaseDate, "the new main storyline entry sets the next release date")
	require.NotNil(t, refreshed.NextReleaseUnit)
	require.Equal(t, uint32(2), *refreshed.NextReleaseUnit, "detected season 2 should be set as next release unit")

	secondUpdated, secondNewMain, err := watchorder.CheckAnimeWatchOrder(context.Background(), baseDir, client, refreshed, false)
	require.NoError(t, err)
	require.False(t, secondUpdated, "check should be throttled when run again within 3 days")
	require.False(t, secondNewMain)

	orders, err := watchorder.LoadWatchOrders(baseDir)
	require.NoError(t, err)
	rec, _, found := watchorder.FindWatchOrderRecord(orders, "tt990001", 0, "Example Anime")
	require.True(t, found)
	require.NotNil(t, rec.LastCheckedAt)
	require.Len(t, rec.Items, 2)

	before, err := os.ReadFile(watchorder.WatchOrdersFilePath(baseDir))
	require.NoError(t, err)
	_, _, err = watchorder.CheckAnimeWatchOrder(context.Background(), baseDir, client, refreshed, true)
	require.NoError(t, err)
	after, err := os.ReadFile(watchorder.WatchOrdersFilePath(baseDir))
	require.NoError(t, err)
	require.Equal(t, string(before), string(after),
		"a no-op watch order refresh must leave the shared file untouched")
}

// A season AniList 404s looks exactly like a franchise that never had one, and
// the count correction would rewrite the stored total from that partial graph.
func TestSkippedAniListEdgeKeepsTheStoredSeasonCount(t *testing.T) {
	baseDir := useEventStoreStorage(t)

	tags := []string{core.AnimeTag}
	storage.SaveItem(core.MediaItem{
		ID:         "tt990042",
		Title:      "Shrinking Franchise",
		Type:       core.MediaTypeTV,
		Tags:       &tags,
		TotalUnits: ptr(uint32(24)),
		AddedAt:    time.Now().UTC(),
	})

	require.NoError(t, app.SaveWatchOrderRecord(baseDir, watchorder.WatchOrderRecord{
		AniListID:   900001,
		WatchlistID: "tt990042",
		Title:       "Shrinking Franchise",
		Items: []watchorder.WatchOrderStoredEntry{
			watchorder.EntryFromNode(watchorder.WatchOrderNode{ID: 900001, TitleEnglish: "Shrinking Franchise", Format: anilist.MediaFormatTv, StartDate: "2024-01-07"}, watchorder.WatchOrderSectionMain, 0, false, "tt990042"),
		},
	}))

	server := stubAniListServer(t, func(op string, id uint64, _ string) (int, string) {
		switch {
		case op == "MediaRelations" && id == 900001:
			return 0, `{"data":{"Media":{"id":900001,"title":{"romaji":"Shrinking Franchise","english":"Shrinking Franchise"},"format":"TV","episodes":24,"status":"FINISHED","startDate":{"year":2024,"month":1,"day":7},"relations":{"edges":[{"relationType":"SEQUEL","node":{"id":900002,"title":{"english":"Shrinking Franchise Season 2"},"format":"TV","startDate":{"year":2025,"month":1,"day":7}}}]}}}}`
		case op == "MediaRelations":
			return http.StatusNotFound, `{"errors":[{"message":"Not Found."}]}`
		default:
			return 0, `{}`
		}
	})

	client := watchorder.NewAniListClient(server.URL, server.Client())
	item := storage.GetItem("tt990042")
	require.NotNil(t, item)

	_, _, err := watchorder.CheckAnimeWatchOrder(context.Background(), baseDir, client, item, true)
	require.NoError(t, err)

	refreshed := storage.GetItem("tt990042")
	require.NotNil(t, refreshed)
	require.NotNil(t, refreshed.TotalUnits)
	require.Equal(t, uint32(24), *refreshed.TotalUnits,
		"a skipped franchise edge must not rewrite the stored season count")
}

// A throttled repair persists derived item fields. Failure must be surfaced and
// must leave the recent check stamp in place so the next pass retries it.
func TestThrottledWatchOrderRepairSurfacesPersistenceFailureAndRetries(t *testing.T) {
	baseDir := useEventStoreStorage(t)
	const id = "tt7000094"
	storage.SaveItem(core.MediaItem{ID: id, Type: core.MediaTypeTV, Title: "Repair Probe"})

	record := watchorder.WatchOrderRecord{
		AniListID: 1600001, WatchlistID: id, Title: "Repair Probe",
		Items: []watchorder.WatchOrderStoredEntry{
			soloLevelingRow(1600001, "Repair Probe", "2020-01-01"),
			soloLevelingRow(1600002, "Repair Probe Season 2", "2022-01-01"),
		},
	}
	require.NoError(t, app.SaveWatchOrderRecord(baseDir, record))

	item := storage.GetItem(id)
	require.NotNil(t, item)
	orders, err := watchorder.LoadWatchOrders(baseDir)
	require.NoError(t, err)
	lookup := watchorder.ResolveWatchOrderLookup(item, orders)
	require.True(t, lookup.Found)
	checkedAt := time.Now().UTC()
	core.RecordAnimeWatchOrderChecked(lookup.Key, checkedAt)

	store, ok := core.CurrentEventStore().(*storage.JSONLStore)
	require.True(t, ok)
	core.SetEventStore(&patchFailureStore{JSONLStore: store, appendErr: errors.New("journal write failed")})
	server := stubAniListServer(t, func(op string, _ uint64, _ string) (int, string) {
		t.Fatalf("a throttled repair must not fetch AniList (%s)", op)
		return 0, `{}`
	})
	client := watchorder.NewAniListClient(server.URL, server.Client())

	updated, hasNewMain, err := watchorder.CheckAnimeWatchOrder(context.Background(), baseDir, client, item, false)
	require.ErrorContains(t, err, "persist watch order repair")
	require.False(t, updated)
	require.False(t, hasNewMain)
	require.Nil(t, storage.GetItem(id).TotalUnits, "the failed repair must not claim persisted state")
	stampAfterFailure, stamped := core.GetAnimeWatchOrderChecked(lookup.Key)
	require.True(t, stamped)
	require.Equal(t, checkedAt.Truncate(time.Second), stampAfterFailure, "failure must keep the refresh eligible for repair")

	core.SetEventStore(store)
	storage.RefreshEventStoreFromDisk()
	retried, _, err := watchorder.CheckAnimeWatchOrder(context.Background(), baseDir, client, storage.GetItem(id), false)
	require.NoError(t, err)
	require.False(t, retried)
	repaired := storage.GetItem(id)
	require.NotNil(t, repaired)
	require.Equal(t, uint32(2), lo.FromPtr(repaired.TotalUnits), "the retry must persist the repaired count")
}

func TestCheckAnimeWatchOrderReplacesRecordOfAnotherShow(t *testing.T) {
	baseDir := useEventStoreStorage(t)

	tags := []string{core.AnimeTag}
	storage.SaveItem(core.MediaItem{
		ID:         "tt13463778",
		Title:      "Example Series D",
		Type:       core.MediaTypeTV,
		Tags:       &tags,
		TotalUnits: ptr(uint32(1)),
		Progress:   ptr(uint32(1)),
		AddedAt:    time.Now().UTC(),
	})
	require.NoError(t, app.SaveWatchOrderRecord(baseDir, girlfriendsFranchiseRecord()))

	server := stubAniListServer(t, func(op string, id uint64, _ string) (int, string) {
		switch op {
		case "SearchAnime":
			return 0, girlfriendGirlfriendSearchJSON
		case "MediaRelations":
			if id == 126192 {
				return 0, girlfriendRelationsJSON(126192, "Example Series D", "Example Series D", 154692, "Example Series D Season 2", "Example Series D Season 2")
			}
			return 0, girlfriendRelationsJSON(113813, "Kanojo, Okarishimasu", "Rent-a-Girlfriend", 124410, "Kanojo, Okarishimasu 2nd Season", "Rent-a-Girlfriend Season 2")
		default:
			return 0, `{}`
		}
	})

	client := watchorder.NewAniListClient(server.URL, server.Client())
	item := storage.GetItem("tt13463778")
	require.NotNil(t, item)
	_, _, err := watchorder.CheckAnimeWatchOrder(context.Background(), baseDir, client, item, true)
	require.NoError(t, err)

	orders, err := watchorder.LoadWatchOrders(baseDir)
	require.NoError(t, err)
	rec, _, found := watchorder.FindWatchOrderRecord(orders, "tt13463778", 0, "Example Series D")
	require.True(t, found)
	require.Equal(t, uint64(126192), uint64(rec.AniListID),
		"the record must be re-resolved to the show the title names")
	require.Equal(t, "Example Series D", rec.Title)
	require.Len(t, rec.Items, 2)
	ids := make([]uint64, 0, len(rec.Items))
	for _, entry := range rec.Items {
		ids = append(ids, uint64(entry.ID))
	}
	require.ElementsMatch(t, []uint64{126192, 154692}, ids,
		"Rent-a-Girlfriend rows must be gone")
	require.NotContains(t, orders, "al:113813")
}

func TestCheckAllAnimeWatchOrdersBatch(t *testing.T) {
	baseDir := useEventStoreStorage(t)

	tags := []string{"anime"}
	storage.SaveItem(core.MediaItem{ID: "tt_a1", Title: "Example Series F", Type: core.MediaTypeTV, Tags: &tags, AddedAt: time.Now().UTC()})
	storage.SaveItem(core.MediaItem{ID: "tt_a2", Title: "Non-Anime Movie", Type: core.MediaTypeMovie, AddedAt: time.Now().UTC()})

	stubDefaultAniListEndpoint(t, func(op string, _ uint64, _ string) (int, string) {
		switch op {
		case "SearchAnime":
			return 0, `{"data":{"Page":{"media":[{"id":154587,"idMal":52991,"siteUrl":"https://anilist.co/anime/154587","title":{"english":"Example Series F"}}]}}}`
		case "MediaRelations":
			return 0, `{"data":{"Media":{"id":154587,"idMal":52991,"siteUrl":"https://anilist.co/anime/154587","title":{"english":"Example Series F"},"format":"TV","startDate":{"year":2023,"month":9,"day":29},"coverImage":{"large":"https://img.test/example-series-f.jpg"},"relations":{"edges":[]}}}}`
		default:
			return 0, `{}`
		}
	})

	updated := watchorder.CheckAllAnimeWatchOrders(context.Background(), baseDir, true)
	require.Equal(t, 1, updated, "only the anime show should be scanned")
}

// The second request answers with nothing updated while the first still runs.
func TestCheckAllAnimeWatchOrdersSkipsADuplicatePass(t *testing.T) {
	baseDir := useEventStoreStorage(t)

	tags := []string{"anime"}
	storage.SaveItem(core.MediaItem{ID: "tt_a1", Title: "Example Series F", Type: core.MediaTypeTV, Tags: &tags, AddedAt: time.Now().UTC()})

	entered := make(chan struct{})
	release := make(chan struct{})
	var searches atomic.Int32
	stubDefaultAniListEndpoint(t, func(op string, _ uint64, _ string) (int, string) {
		switch op {
		case "SearchAnime":
			if searches.Add(1) == 1 {
				close(entered)
				select {
				case <-release:
				case <-time.After(10 * time.Second):
				}
			}
			return 0, `{"data":{"Page":{"media":[{"id":154587,"idMal":52991,"siteUrl":"https://anilist.co/anime/154587","title":{"english":"Example Series F"}}]}}}`
		case "MediaRelations":
			return 0, `{"data":{"Media":{"id":154587,"idMal":52991,"siteUrl":"https://anilist.co/anime/154587","title":{"english":"Example Series F"},"format":"TV","startDate":{"year":2023,"month":9,"day":29},"coverImage":{"large":"https://img.test/example-series-f.jpg"},"relations":{"edges":[]}}}}`
		default:
			return 0, `{}`
		}
	})

	firstDone := make(chan int, 1)
	go func() {
		updated, _ := watchorder.CheckAllAnimeWatchOrdersReportErrors(context.Background(), baseDir, true)
		firstDone <- updated
	}()
	<-entered

	secondDone := make(chan int, 1)
	go func() {
		updated, _ := watchorder.CheckAllAnimeWatchOrdersReportErrors(context.Background(), baseDir, true)
		secondDone <- updated
	}()
	select {
	case updated := <-secondDone:
		require.Equal(t, 0, updated, "the duplicate request must not start another pass")
	case <-time.After(2 * time.Second):
		close(release)
		t.Fatal("a duplicate pass must answer without waiting on the running one")
	}

	close(release)
	require.Equal(t, 1, <-firstDone)
	require.EqualValues(t, 1, searches.Load())
}

func TestCheckAnimeWatchOrderPreservesConcurrentClientEdits(t *testing.T) {
	baseDir := useEventStoreStorage(t)

	tags := []string{core.AnimeTag}
	storage.SaveItem(core.MediaItem{
		ID:         "tt990002",
		Title:      "Example Anime",
		Type:       core.MediaTypeTV,
		Tags:       &tags,
		TotalUnits: ptr(uint32(1)),
		Progress:   ptr(uint32(1)),
		AddedAt:    time.Now().UTC(),
	})

	seenEntry := watchorder.EntryFromNode(watchorder.WatchOrderNode{ID: 900001, TitleEnglish: "Example Anime", Format: anilist.MediaFormatTv},
		watchorder.WatchOrderSectionMain, 0, false, "tt990002")
	require.NoError(t, app.SaveWatchOrderRecord(baseDir, watchorder.WatchOrderRecord{
		AniListID:   900001,
		WatchlistID: "tt990002",
		Title:       "Example Anime",
		Items:       []watchorder.WatchOrderStoredEntry{seenEntry},
	}))

	var once sync.Once
	server := stubAniListServer(t, func(op string, _ uint64, _ string) (int, string) {
		switch op {
		case "SearchAnime":
			return 0, `{"data":{"Page":{"media":[{"id":900001,"idMal":900004,"siteUrl":"https://anilist.co/anime/900001","title":{"romaji":"Example Anime","english":"Example Anime"}}]}}}`
		case "MediaRelations":
			once.Do(func() {
				marked := seenEntry
				marked.Seen = true
				require.NoError(t, app.SaveWatchOrderRecord(baseDir, watchorder.WatchOrderRecord{
					AniListID:   900001,
					WatchlistID: "tt990002",
					Title:       "Example Anime",
					Overrides:   map[string]map[watchorder.WatchOrderOverrideField]string{"900002": {watchorder.WatchOrderOverrideFieldFormat: string(anilist.MediaFormatTv)}},
					Items:       []watchorder.WatchOrderStoredEntry{marked},
				}))
			})
			return 0, `{"data":{"Media":{"id":900001,"format":"TV","episodes":12,"status":"FINISHED","title":{"romaji":"Example Anime","english":"Example Anime"},"relations":{"edges":[{"relationType":"SEQUEL","node":{"id":900002,"format":"TV","episodes":13,"status":"NOT_YET_RELEASED","title":{"romaji":"Example Anime 2","english":"Example Anime Season 2"},"startDate":{"year":2099,"month":12,"day":15}}}]}}}}`
		default:
			return 0, `{}`
		}
	})

	client := watchorder.NewAniListClient(server.URL, server.Client())
	item := storage.GetItem("tt990002")
	require.NotNil(t, item)
	updated, _, err := watchorder.CheckAnimeWatchOrder(context.Background(), baseDir, client, item, true)
	require.NoError(t, err)
	require.True(t, updated)

	record, _, found := watchorder.FindWatchOrderRecord(LoadWatchOrdersOrFail(t, baseDir), "tt990002", 900001, "")
	require.True(t, found)
	require.Len(t, record.Items, 2, "the refresh adds the fetched season")
	require.Equal(t, "TV", record.Overrides["900002"][watchorder.WatchOrderOverrideFieldFormat],
		"an override saved during the fetch must survive the refresh")
	seen := false
	for _, entry := range record.Items {
		if uint64(entry.ID) == 900001 {
			seen = entry.Seen
		}
	}
	require.True(t, seen, "a seen flag saved during the fetch must survive the refresh")
}

func soloLevelingRow(id uint64, title, start string) watchorder.WatchOrderStoredEntry {
	return watchorder.EntryFromNode(watchorder.WatchOrderNode{
		ID: id, TitleEnglish: title, Format: anilist.MediaFormatTv, Episodes: 12,
		Status: anilist.MediaStatusFinished, StartDate: start,
	}, watchorder.WatchOrderSectionMain, 0, false, "")
}

// The AniList call can outlive a client edit to the item itself. A field the
// season layout did not change must not be copied back from the snapshot the
// request started with.
func TestCheckAnimeWatchOrderKeepsTotalUnitsWrittenDuringTheRequest(t *testing.T) {
	baseDir := useEventStoreStorage(t)

	tags := []string{core.AnimeTag}
	storage.SaveItem(core.MediaItem{
		ID:         "tt990003",
		Title:      "Example Anime",
		Type:       core.MediaTypeTV,
		Tags:       &tags,
		TotalUnits: ptr(uint32(1)),
		Progress:   ptr(uint32(1)),
		AddedAt:    time.Now().UTC(),
	})
	require.NoError(t, app.SaveWatchOrderRecord(baseDir, watchorder.WatchOrderRecord{
		AniListID:   900001,
		WatchlistID: "tt990003",
		Title:       "Example Anime",
		Items:       []watchorder.WatchOrderStoredEntry{soloLevelingRow(900001, "Example Anime", "2024-01-07")},
	}))

	var once sync.Once
	server := stubAniListServer(t, func(op string, id uint64, _ string) (int, string) {
		switch op {
		case "MediaRelations":
			once.Do(func() {
				// The client corrects the episode count while AniList is answering.
				require.NoError(t, storage.UpdateItemWatchOrderState("tt990003", func(item *core.MediaItem) {
					item.TotalUnits = ptr(uint32(9))
				}))
			})
			if id == 900002 {
				return 0, `{"data":{"Media":{"id":900002,"format":"TV","episodes":13,"status":"NOT_YET_RELEASED","title":{"romaji":"Example Anime 2","english":"Example Anime Season 2"},"startDate":{"year":2099,"month":12,"day":15}}}}`
			}
			return 0, `{"data":{"Media":{"id":900001,"format":"TV","episodes":12,"status":"FINISHED","title":{"romaji":"Example Anime","english":"Example Anime"},"startDate":{"year":2024,"month":1,"day":7},"relations":{"edges":[{"relationType":"SEQUEL","node":{"id":900002,"format":"TV","episodes":13,"status":"NOT_YET_RELEASED","title":{"romaji":"Example Anime 2","english":"Example Anime Season 2"},"startDate":{"year":2099,"month":12,"day":15}}}]}}}}`
		default:
			return 0, `{}`
		}
	})

	client := watchorder.NewAniListClient(server.URL, server.Client())
	item := storage.GetItem("tt990003")
	require.NotNil(t, item)
	updated, _, err := watchorder.CheckAnimeWatchOrder(context.Background(), baseDir, client, item, true)
	require.NoError(t, err)
	require.True(t, updated)

	refreshed := storage.GetItem("tt990003")
	require.NotNil(t, refreshed)
	require.Equal(t, uint32(9), lo.FromPtr(refreshed.TotalUnits),
		"the season count did not change, so the client's correction must stand")
	// The refresh's own fields are still written.
	require.Equal(t, "2099-12-15", lo.FromPtr(refreshed.NextReleaseDate))
	require.Equal(t, uint32(2), lo.FromPtr(refreshed.NextReleaseUnit))
}

// SetProgress clears the premiere pins: a season the user has now watched is not
// waiting to premiere. A refresh that changed neither pin must not restore them.
func TestCheckAnimeWatchOrderKeepsClearedPremierePinsDuringTheRequest(t *testing.T) {
	baseDir := useEventStoreStorage(t)

	tags := []string{core.AnimeTag}
	storage.SaveItem(core.MediaItem{
		ID:                    "tt990004",
		Title:                 "Example Anime",
		Type:                  core.MediaTypeTV,
		Tags:                  &tags,
		TotalUnits:            ptr(uint32(3)),
		Progress:              ptr(uint32(1)),
		PremiereStartedSeason: ptr(uint32(2)),
		PremiereStartedDate:   ptr("2025-01-10"),
		AddedAt:               time.Now().UTC(),
	})
	require.NoError(t, app.SaveWatchOrderRecord(baseDir, watchorder.WatchOrderRecord{
		AniListID:   900001,
		WatchlistID: "tt990004",
		Title:       "Example Anime",
		Items: []watchorder.WatchOrderStoredEntry{
			soloLevelingRow(900001, "Example Anime", "2024-01-07"),
			soloLevelingRow(900002, "Example Anime Season 2", "2025-01-10"),
		},
	}))

	var once sync.Once
	server := stubAniListServer(t, func(op string, id uint64, _ string) (int, string) {
		switch op {
		case "MediaRelations":
			once.Do(func() {
				// Watching an episode clears the pins while AniList is answering.
				require.NoError(t, storage.SetProgress("tt990004", core.SetProgressPayload{Progress: ptr(uint32(1))}))
			})
			switch id {
			case 900002:
				return 0, `{"data":{"Media":{"id":900002,"format":"TV","episodes":12,"status":"FINISHED","title":{"romaji":"Example Anime 2","english":"Example Anime Season 2"},"startDate":{"year":2025,"month":1,"day":10},"relations":{"edges":[{"relationType":"SEQUEL","node":{"id":900003,"format":"TV","episodes":13,"status":"NOT_YET_RELEASED","title":{"romaji":"Example Anime 3","english":"Example Anime Season 3"},"startDate":{"year":2099,"month":12,"day":15}}}]}}}}`
			case 900003:
				return 0, `{"data":{"Media":{"id":900003,"format":"TV","episodes":13,"status":"NOT_YET_RELEASED","title":{"romaji":"Example Anime 3","english":"Example Anime Season 3"},"startDate":{"year":2099,"month":12,"day":15}}}}`
			}
			return 0, `{"data":{"Media":{"id":900001,"format":"TV","episodes":12,"status":"FINISHED","title":{"romaji":"Example Anime","english":"Example Anime"},"startDate":{"year":2024,"month":1,"day":7},"relations":{"edges":[{"relationType":"SEQUEL","node":{"id":900002,"format":"TV","episodes":12,"status":"FINISHED","title":{"romaji":"Example Anime 2","english":"Example Anime Season 2"},"startDate":{"year":2025,"month":1,"day":10}}}]}}}}`
		default:
			return 0, `{}`
		}
	})

	client := watchorder.NewAniListClient(server.URL, server.Client())
	item := storage.GetItem("tt990004")
	require.NotNil(t, item)
	updated, _, err := watchorder.CheckAnimeWatchOrder(context.Background(), baseDir, client, item, true)
	require.NoError(t, err)
	require.True(t, updated)

	refreshed := storage.GetItem("tt990004")
	require.NotNil(t, refreshed)
	require.Nil(t, refreshed.PremiereStartedSeason,
		"a pin the season layout did not touch must stay cleared")
	require.Nil(t, refreshed.PremiereStartedDate)
	require.Equal(t, "2099-12-15", lo.FromPtr(refreshed.NextReleaseDate),
		"the refresh still arms the season it found")
}

// A refused publication must not record the per-machine episode-check stamp:
// doing so left the title unretried for the whole interval while the air date
// the pass found was never written.
func TestCheckLatestSeasonEpisodesRetriesAfterPublicationRefused(t *testing.T) {
	setupEventStoreTest(t)
	baseDir := core.GetBaseDir()

	storage.SaveItem(core.MediaItem{
		ID: "tt9300123", Type: core.MediaTypeTV, Title: "Refused Air Date", Status: ptr(string(core.MediaStatusAiring)),
	})
	require.NoError(t, app.SaveWatchOrderRecord(baseDir, watchorder.WatchOrderRecord{
		AniListID: 213805, WatchlistID: "tt9300123", Title: "Refused Air Date",
		Items: []watchorder.WatchOrderStoredEntry{
			watchorder.EntryFromNode(watchorder.WatchOrderNode{ID: 213805, TitleEnglish: "Refused Air Date Season 2",
				Format: anilist.MediaFormatTv, Status: anilist.MediaStatusReleasing, StartDate: "2026-10-01"},
				watchorder.WatchOrderSectionMain, 0, false, "tt9300123"),
		},
	}))

	airedAt := time.Now().Add(-48 * time.Hour).Unix()
	requests := 0
	server := stubAniListServer(t, func(op string, _ uint64, _ string) (int, string) {
		if op != "AnimeAiringSchedule" {
			return 0, `{}`
		}
		requests++
		return 0, fmt.Sprintf(`{"data":{"Media":{"id":213805,"format":"TV","status":"RELEASING",
			"title":{"romaji":"Example Series A Original Season 2","english":"Refused Air Date Season 2"},
			"airingSchedule":{"pageInfo":{"total":1},"nodes":[{"airingAt":%d,"episode":6}]}}}}`, airedAt)
	})
	newClient := func() *watchorder.AniListClient {
		// A fresh client per pass: the in-memory schedule cache must not hide
		// whether the second pass asked AniList again.
		return watchorder.NewAniListClient(server.URL, server.Client())
	}

	refused := context.WithValue(context.Background(), core.MasterPublicationKey{},
		func(context.Context) error { return errors.New("watchlist master changed before publication") })
	_, err := watchorder.CheckLatestSeasonEpisodes(refused, baseDir, newClient(), storage.GetItem("tt9300123"))
	require.Error(t, err)
	_, stamped := core.GetAnimeEpisodesChecked("tt9300123")
	require.False(t, stamped, "a pass that did not persist must leave the title eligible")
	require.Equal(t, 1, requests)

	updated, err := watchorder.CheckLatestSeasonEpisodes(context.Background(), baseDir, newClient(), storage.GetItem("tt9300123"))
	require.NoError(t, err)
	require.True(t, updated)
	require.Equal(t, 2, requests, "the retry must ask AniList for the schedule again")

	airedDate := time.Unix(airedAt, 0).UTC().Format(time.DateOnly)
	stored := storage.GetItem("tt9300123")
	require.NotNil(t, stored.LastAirDate)
	require.Equal(t, airedDate, *stored.LastAirDate)

	core.CurrentEventStore().(*storage.JSONLStore).InvalidateCache()
	reloaded := storage.GetItem("tt9300123")
	require.NotNil(t, reloaded.LastAirDate, "the retried air date must survive a reload")
	require.Equal(t, airedDate, *reloaded.LastAirDate)
}

func TestCheckAllAnimeWatchOrdersSkipsIgnoredShows(t *testing.T) {
	baseDir := useEventStoreStorage(t)

	cfgJSON := `{"ignored_anilist_shows":["tt12590266","cyberpunk: edgerunners"]}`
	require.NoError(t, os.WriteFile(filepath.Join(baseDir, core.MymediaConfigFilename), []byte(cfgJSON), 0o644))

	tags := []string{"anime"}
	storage.SaveItem(core.MediaItem{ID: "tt12590266", Title: "Cyberpunk: Edgerunners", Type: core.MediaTypeTV, Tags: &tags, AddedAt: time.Now().UTC()})

	searches := 0
	stubDefaultAniListEndpoint(t, func(string, uint64, string) (int, string) {
		searches++
		return http.StatusInternalServerError, `{"errors":[{"message":"server error"}]}`
	})

	updated, failures := watchorder.CheckAllAnimeWatchOrdersReportErrors(context.Background(), baseDir, false)
	require.Zero(t, updated)
	require.Empty(t, failures, "ignored show must not produce failures")
	require.Zero(t, searches, "ignored show must not be checked when !force")

	_, forcedFailures := watchorder.CheckAllAnimeWatchOrdersReportErrors(context.Background(), baseDir, true)
	require.Empty(t, forcedFailures, "forced failures for ignored shows must be suppressed")
}

// The sweep's candidate set is policy, not mechanics: films and shows that are
// not deleted, not ignored unless forced, and anime by tag, id or record.
func TestAnimeWatchOrderCandidatesFilterByKindIgnoreStateAndForce(t *testing.T) {
	useEventStoreStorage(t)
	anime := []string{"anime"}
	items := []core.MediaItem{
		{ID: "tt1000001", Title: "Anime Show", Type: core.MediaTypeTV, Tags: &anime},
		{ID: "tt1000002", Title: "Plain Show", Type: core.MediaTypeTV},
		{ID: "tt1000003", Title: "Deleted Anime", Type: core.MediaTypeTV, Tags: &anime, IsDeleted: ptr(true)},
		{ID: "tt1000004", Title: "Anime Book", Type: core.MediaTypeBook, Tags: &anime},
		{ID: "al:9", Title: "Imported", Type: core.MediaTypeMovie},
	}
	idsOf := func(items []core.MediaItem) []string {
		ids := make([]string, 0, len(items))
		for _, item := range items {
			ids = append(ids, item.ID)
		}
		return ids
	}

	require.Equal(t, []string{"tt1000001", "al:9"}, idsOf(watchorder.AnimeWatchOrderCandidates(items, nil, true)),
		"deleted, non-video and untagged titles are never candidates")

	require.True(t, storage.AddIgnored("tt1000001"))
	require.Equal(t, []string{"al:9"}, idsOf(watchorder.AnimeWatchOrderCandidates(items, nil, false)),
		"an ignored title leaves the sweep unless it is forced")
	require.Equal(t, []string{"tt1000001", "al:9"}, idsOf(watchorder.AnimeWatchOrderCandidates(items, nil, true)),
		"a forced sweep keeps ignored titles")
}
