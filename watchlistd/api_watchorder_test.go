package watchlist

import (
	"context"
	"encoding/json"
	"io"
	"net/http"
	"net/http/httptest"
	"os"
	"strings"
	"sync/atomic"
	"testing"
	"time"

	"github.com/actions-bot-builder/dotfiles/watchlistd/anilist"
	app "github.com/actions-bot-builder/dotfiles/watchlistd/app"
	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	storage "github.com/actions-bot-builder/dotfiles/watchlistd/storage"
	watchorder "github.com/actions-bot-builder/dotfiles/watchlistd/watchorder"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
	"github.com/stretchr/testify/require"
)

func TestGetWatchOrderSurvivesHTTPRequestCancellation(t *testing.T) {
	entered := make(chan struct{})
	requestCanceled := make(chan struct{})
	release := make(chan struct{})
	var released atomic.Bool
	releaseResponse := func() {
		if released.CompareAndSwap(false, true) {
			close(release)
		}
	}
	defer releaseResponse()
	provider := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		body, _ := io.ReadAll(r.Body)
		var request anilistRequest
		_ = json.Unmarshal(body, &request)
		w.Header().Set("Content-Type", "application/json")
		switch request.OperationName {
		case "SearchAnime":
			close(entered)
			select {
			case <-r.Context().Done():
				close(requestCanceled)
				return
			case <-release:
				_, _ = io.WriteString(w, `{"data":{"Page":{"media":[{"id":42,"siteUrl":"https://anilist.co/anime/42","title":{"romaji":"Cancel Safe Anime","english":"Cancel Safe Anime"}}]}}}`)
			}
		case "MediaRelations":
			_, _ = io.WriteString(w, `{"data":{"Media":{"id":42,"siteUrl":"https://anilist.co/anime/42","title":{"romaji":"Cancel Safe Anime","english":"Cancel Safe Anime"},"format":"TV","relations":{"edges":[]}}}}`)
		default:
			w.WriteHeader(http.StatusBadRequest)
		}
	}))
	defer provider.Close()
	previousEndpoint := watchorder.DefaultAniListEndpoint
	watchorder.DefaultAniListEndpoint = provider.URL
	defer func() { watchorder.DefaultAniListEndpoint = previousEndpoint }()
	handler, _, _ := setupTestApp(t)

	requestCtx, cancel := context.WithCancel(context.Background())
	request := httptest.NewRequestWithContext(requestCtx, http.MethodGet,
		"/api/anime/watch-order?title=Cancel%20Safe%20Anime", nil)
	response := httptest.NewRecorder()
	finished := make(chan struct{})
	go func() {
		handler.ServeHTTP(response, request)
		close(finished)
	}()
	select {
	case <-entered:
	case <-time.After(5 * time.Second):
		t.Fatal("watch-order handler did not start its AniList search")
	}
	cancel()
	select {
	case <-requestCanceled:
		t.Fatal("AniList request inherited the disconnected HTTP request context")
	case <-time.After(100 * time.Millisecond):
	}
	releaseResponse()
	select {
	case <-finished:
	case <-time.After(5 * time.Second):
		t.Fatal("watch-order handler did not finish after AniList replied")
	}
	require.Equal(t, http.StatusOK, response.Code, response.Body.String())
}

func TestGetWatchOrderForceRefetchesStoredRecord(t *testing.T) {
	setupEventStoreTest(t)
	baseDir := core.GetBaseDir()

	require.NoError(t, app.SaveWatchOrderRecord(baseDir, watchorder.WatchOrderRecord{
		AniListID:   900001,
		WatchlistID: "tt990001",
		Title:       "Example Anime",
		Items: []watchorder.WatchOrderStoredEntry{
			watchorder.EntryFromNode(watchorder.WatchOrderNode{ID: 900001, TitleEnglish: "Example Anime", Format: anilist.MediaFormatTv},
				watchorder.WatchOrderSectionMain, 0, false, "tt990001"),
		},
	}))

	fetches := 0
	stubDefaultAniListEndpoint(t, func(op string, _ uint64, _ string) (int, string) {
		fetches++
		switch op {
		case "SearchAnime":
			return 0, `{"data":{"Page":{"media":[{"id":900001,"idMal":900004,"siteUrl":"https://anilist.co/anime/900001","title":{"romaji":"Example Anime","english":"Example Anime"}}]}}}`
		case "MediaRelations":
			return 0, `{"data":{"Media":{"id":900001,"idMal":900004,"siteUrl":"https://anilist.co/anime/900001","title":{"romaji":"Example Anime","english":"Example Anime"},"format":"TV","episodes":12,"status":"FINISHED","startDate":{"year":2024,"month":1,"day":7},"coverImage":{"large":"https://img.test/sl.jpg"},"relations":{"edges":[{"relationType":"SEQUEL","node":{"id":900002,"idMal":900005,"siteUrl":"https://anilist.co/anime/900002","title":{"romaji":"Example Anime Season 2","english":"Example Anime Season 2"},"format":"TV","episodes":13,"status":"NOT_YET_RELEASED","startDate":{"year":2026,"month":12,"day":15},"coverImage":{"large":"https://img.test/sl2.jpg"}}}]}}}}`
		default:
			return 0, `{}`
		}
	})

	server := &app.WatchlistServer{DaemonCtx: context.Background()}
	title := "Example Anime"
	watchlistID := "tt990001"
	params := watchlistapi.GetWatchOrderParams{Title: &title, Id: &watchlistID}

	cached, err := server.GetWatchOrder(context.Background(), watchlistapi.GetWatchOrderRequestObject{Params: params})
	require.NoError(t, err)
	require.Zero(t, fetches, "an unforced lookup must serve the stored record")
	require.Len(t, *cached.(watchlistapi.GetWatchOrder200JSONResponse).Items, 1)

	force := true
	params.Force = &force
	refreshed, err := server.GetWatchOrder(context.Background(), watchlistapi.GetWatchOrderRequestObject{Params: params})
	require.NoError(t, err)
	require.NotZero(t, fetches, "force must reach AniList")
	require.Len(t, *refreshed.(watchlistapi.GetWatchOrder200JSONResponse).Items, 2,
		"the refreshed franchise must include the new season")
}

// girlfriendWatchOrderFixture answers the AniList calls the Girlfriend,
// Girlfriend repair makes: a relevance-ranked search and the two franchises'
// relation graphs.
func girlfriendWatchOrderFixture(t *testing.T) http.HandlerFunc {
	return func(w http.ResponseWriter, r *http.Request) {
		w.Header().Set("Content-Type", "application/json")
		body, _ := io.ReadAll(r.Body)
		switch decodeAniListRequest(t, body).OperationName {
		case "SearchAnime":
			_, _ = w.Write([]byte(girlfriendGirlfriendSearchJSON))
		case "MediaRelations":
			request := decodeAniListRequest(t, body)
			if request.Variables.ID == 126192 {
				_, _ = w.Write([]byte(girlfriendRelationsJSON(126192, "Example Series D", "Example Series D",
					154692, "Example Series D Season 2", "Example Series D Season 2")))
				return
			}
			_, _ = w.Write([]byte(girlfriendRelationsJSON(113813, "Kanojo, Okarishimasu", "Rent-a-Girlfriend",
				124410, "Kanojo, Okarishimasu 2nd Season", "Rent-a-Girlfriend Season 2")))
		default:
			_, _ = w.Write([]byte(`{}`))
		}
	}
}

func TestGetWatchOrderReplacesRecordOfAnotherShow(t *testing.T) {
	setupEventStoreTest(t)
	baseDir := core.GetBaseDir()
	require.NoError(t, app.SaveWatchOrderRecord(baseDir, girlfriendsFranchiseRecord()))

	fake := httptest.NewServer(girlfriendWatchOrderFixture(t))
	t.Cleanup(fake.Close)

	server := newWatchOrderTestServer(t, watchorder.NewAniListClient(fake.URL, fake.Client()))

	title := "Example Series D"
	watchlistID := "tt13463778"
	resp, err := server.GetWatchOrder(context.Background(),
		watchlistapi.GetWatchOrderRequestObject{Params: watchlistapi.GetWatchOrderParams{
			Title: &title, Id: &watchlistID,
		}})
	require.NoError(t, err)

	ok, isOK := resp.(watchlistapi.GetWatchOrder200JSONResponse)
	require.True(t, isOK, "expected a 200 response, got %T", resp)
	require.NotNil(t, ok.AnilistId)
	require.Equal(t, int64(126192), *ok.AnilistId)
	require.NotNil(t, ok.Items)
	require.Len(t, *ok.Items, 2)
	for _, item := range *ok.Items {
		require.NotEqual(t, int64(113813), item.Id, "Rent-a-Girlfriend must not be served")
		require.NotEqual(t, int64(124410), item.Id, "Rent-a-Girlfriend Season 2 must not be served")
	}

	orders, err := watchorder.LoadWatchOrders(baseDir)
	require.NoError(t, err)
	rec, _, found := watchorder.FindWatchOrderRecord(orders, watchlistID, 0, title)
	require.True(t, found)
	require.Equal(t, uint64(126192), uint64(rec.AniListID))
	require.True(t, watchorder.RecordMatchesTitle(rec, title))
}

// TestGetWatchOrderKeepsRenamedItemsRecord covers a watchlist item the user
// renamed after its watch order was built: the record's own title is still the
// franchise's, so the refresh must verify against it instead of treating the
// record as another show.
func TestGetWatchOrderKeepsRenamedItemsRecord(t *testing.T) {
	setupEventStoreTest(t)
	baseDir := core.GetBaseDir()
	require.NoError(t, app.SaveWatchOrderRecord(baseDir, watchorder.WatchOrderRecord{
		AniListID:   900001,
		WatchlistID: "tt990001",
		Title:       "Example Anime",
		Items: []watchorder.WatchOrderStoredEntry{
			watchorder.EntryFromNode(watchorder.WatchOrderNode{ID: 900001, TitleEnglish: "Example Anime", Format: anilist.MediaFormatTv},
				watchorder.WatchOrderSectionMain, 0, false, ""),
		},
	}))

	searches := 0
	fake := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		w.Header().Set("Content-Type", "application/json")
		body, _ := io.ReadAll(r.Body)
		switch decodeAniListRequest(t, body).OperationName {
		case "SearchAnime":
			searches++
			_, _ = w.Write([]byte(`{"data":{"Page":{"media":[]}}}`))
		case "MediaRelations":
			_, _ = w.Write([]byte(`{"data":{"Media":{
				"id":900001,"title":{"romaji":"Example Anime","english":"Example Anime"},
				"format":"TV","episodes":12,"status":"FINISHED",
				"startDate":{"year":2024,"month":1,"day":7},
				"relations":{"edges":[]}
			}}}`))
		default:
			_, _ = w.Write([]byte(`{}`))
		}
	}))
	t.Cleanup(fake.Close)

	server := newWatchOrderTestServer(t, watchorder.NewAniListClient(fake.URL, fake.Client()))

	title := "My Custom Watchlist Title"
	watchlistID := "tt990001"
	force := true
	resp, err := server.GetWatchOrder(context.Background(),
		watchlistapi.GetWatchOrderRequestObject{Params: watchlistapi.GetWatchOrderParams{
			Title: &title, Id: &watchlistID, Force: &force,
		}})
	require.NoError(t, err)

	ok, isOK := resp.(watchlistapi.GetWatchOrder200JSONResponse)
	require.True(t, isOK, "expected a 200 response, got %T", resp)
	require.NotNil(t, ok.AnilistId)
	require.Equal(t, int64(900001), *ok.AnilistId)
	require.NotNil(t, ok.Items)
	require.Len(t, *ok.Items, 1)
	require.Equal(t, "Example Anime", ok.Title)
	require.Zero(t, searches,
		"the record's own title still names its franchise, so no re-resolution is needed")
}

func TestGetWatchOrderDoesNotServeAnotherShowsRecord(t *testing.T) {
	setupEventStoreTest(t)
	require.NoError(t, app.SaveWatchOrderRecord(core.GetBaseDir(), girlfriendsFranchiseRecord()))

	fake := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		w.Header().Set("Content-Type", "application/json")
		_, _ = w.Write([]byte(`{"data":null,"errors":[{"message":"service unavailable"}]}`))
	}))
	t.Cleanup(fake.Close)

	server := newWatchOrderTestServer(t, watchorder.NewAniListClient(fake.URL, fake.Client()))

	title := "Example Series D"
	watchlistID := "tt13463778"
	resp, err := server.GetWatchOrder(context.Background(),
		watchlistapi.GetWatchOrderRequestObject{Params: watchlistapi.GetWatchOrderParams{
			Title: &title, Id: &watchlistID,
		}})
	require.NoError(t, err)
	_, isBadGateway := resp.(watchlistapi.GetWatchOrder502JSONResponse)
	require.True(t, isBadGateway,
		"without a refresh the only honest answer is an error, never another show's rows")
}

// TestGetWatchOrderSearchesUnmatchedTitleAtMostDaily covers shows AniList has
// no match for: they never get a record to carry a check stamp, so repeated card
// opens used to spend a search every time.
func TestGetWatchOrderSearchesUnmatchedTitleAtMostDaily(t *testing.T) {
	setupEventStoreTest(t)
	searches := 0
	fake := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		w.Header().Set("Content-Type", "application/json")
		body, _ := io.ReadAll(r.Body)
		if strings.Contains(string(body), "SearchAnime") {
			searches++
			// Only a more popular, unrelated show: no title match, no record.
			_, _ = w.Write([]byte(`{"data":{"Page":{"media":[
				{"id":113813,"title":{"romaji":"Kanojo, Okarishimasu","english":"Rent-a-Girlfriend"}}
			]}}}`))
			return
		}
		_, _ = w.Write([]byte(`{}`))
	}))
	t.Cleanup(fake.Close)

	server := newWatchOrderTestServer(t, watchorder.NewAniListClient(fake.URL, fake.Client()))

	title := "Example Series D"
	watchlistID := "tt13463778"
	force := true
	params := watchlistapi.GetWatchOrderParams{Title: &title, Id: &watchlistID, Force: &force}

	for click := 0; click < 3; click++ {
		resp, err := server.GetWatchOrder(context.Background(),
			watchlistapi.GetWatchOrderRequestObject{Params: params})
		require.NoError(t, err)
		_, isBadGateway := resp.(watchlistapi.GetWatchOrder502JSONResponse)
		require.True(t, isBadGateway, "click %d should report that nothing matched", click)
	}
	require.Equal(t, 1, searches,
		"reopening the same unmatched show within the day must not search AniList again")

	core.RecordAnimeWatchOrderChecked(watchorder.WatchOrderLookupKey(watchlistID, title),
		time.Now().Add(-25*time.Hour))
	resp, err := server.GetWatchOrder(context.Background(),
		watchlistapi.GetWatchOrderRequestObject{Params: params})
	require.NoError(t, err)
	_, isBadGateway := resp.(watchlistapi.GetWatchOrder502JSONResponse)
	require.True(t, isBadGateway)
	require.Equal(t, 2, searches, "a lookup older than a day may run again")
}

func TestGetWatchOrderForceFallsBackToStoredRecord(t *testing.T) {
	setupEventStoreTest(t)
	// The fake AniList always refuses; the production backoff would keep the
	// shared pacer asleep for a minute before the fallback was reached.
	previousRetryBaseDelay := watchorder.AnilistRetryBaseDelay
	watchorder.AnilistRetryBaseDelay = time.Millisecond
	t.Cleanup(func() { watchorder.AnilistRetryBaseDelay = previousRetryBaseDelay })
	baseDir := core.GetBaseDir()

	require.NoError(t, app.SaveWatchOrderRecord(baseDir, watchorder.WatchOrderRecord{
		AniListID:   900001,
		WatchlistID: "tt990001",
		Title:       "Example Anime",
		Items: []watchorder.WatchOrderStoredEntry{
			watchorder.EntryFromNode(watchorder.WatchOrderNode{ID: 900001, TitleEnglish: "Example Anime", Format: anilist.MediaFormatTv},
				watchorder.WatchOrderSectionMain, 0, false, "tt990001"),
		},
	}))

	stubDefaultAniListEndpoint(t, func(string, uint64, string) (int, string) {
		return http.StatusTooManyRequests, `{"data":null,"errors":[{"message":"Too Many Requests."}]}`
	})

	server := &app.WatchlistServer{DaemonCtx: context.Background()}
	title := "Example Anime"
	watchlistID := "tt990001"
	force := true
	resp, err := server.GetWatchOrder(context.Background(),
		watchlistapi.GetWatchOrderRequestObject{Params: watchlistapi.GetWatchOrderParams{
			Title: &title, Id: &watchlistID, Force: &force,
		}})
	require.NoError(t, err, "rate limits must serve the stored record, not a 502")
	require.Len(t, *resp.(watchlistapi.GetWatchOrder200JSONResponse).Items, 1)
}

// The AniList walk behind a forced lookup takes seconds. A client edit that
// lands while it runs (seen flags, a manual order, corrections) must not be
// overwritten by the record the walk was built from.
func TestGetWatchOrderKeepsASaveThatLandsDuringTheWalk(t *testing.T) {
	setupEventStoreTest(t)
	baseDir := core.GetBaseDir()

	require.NoError(t, app.SaveWatchOrderRecord(baseDir, watchorder.WatchOrderRecord{
		AniListID:   900001,
		WatchlistID: "tt990001",
		Title:       "Example Anime",
		Items: []watchorder.WatchOrderStoredEntry{
			watchorder.EntryFromNode(watchorder.WatchOrderNode{ID: 900001, TitleEnglish: "Example Anime", Format: anilist.MediaFormatTv},
				watchorder.WatchOrderSectionMain, 0, false, "tt990001"),
		},
	}))

	saved := false
	stubDefaultAniListEndpoint(t, func(op string, _ uint64, _ string) (int, string) {
		switch op {
		case "MediaRelations":
			if !saved {
				// Mid-walk: the user ticks the first season as seen in the
				// client, before this request writes its record back.
				saved = true
				orders, err := watchorder.LoadWatchOrders(baseDir)
				require.NoError(t, err)
				record := orders["tt990001"]
				record.Items[0].Seen = true
				record.ManualOrder = true
				record.Overrides = map[string]map[watchorder.WatchOrderOverrideField]string{"900001": {watchorder.WatchOrderOverrideFieldIgnored: "true"}}
				orders["tt990001"] = record
				require.NoError(t, watchorder.ReplaceWatchOrders(baseDir, orders))
			}
			return 0, `{"data":{"Media":{"id":900001,"idMal":900004,"siteUrl":"https://anilist.co/anime/900001","title":{"romaji":"Example Anime","english":"Example Anime"},"format":"TV","episodes":12,"status":"FINISHED","startDate":{"year":2024,"month":1,"day":7},"coverImage":{"large":"https://img.test/sl.jpg"},"relations":{"edges":[{"relationType":"SEQUEL","node":{"id":900002,"idMal":900005,"siteUrl":"https://anilist.co/anime/900002","title":{"romaji":"Example Anime Season 2","english":"Example Anime Season 2"},"format":"TV","episodes":13,"status":"NOT_YET_RELEASED","startDate":{"year":2026,"month":12,"day":15},"coverImage":{"large":"https://img.test/sl2.jpg"}}}]}}}}`
		default:
			return 0, `{}`
		}
	})

	server := &app.WatchlistServer{DaemonCtx: context.Background()}
	title := "Example Anime"
	watchlistID := "tt990001"
	force := true
	resp, err := server.GetWatchOrder(context.Background(),
		watchlistapi.GetWatchOrderRequestObject{Params: watchlistapi.GetWatchOrderParams{
			Title: &title, Id: &watchlistID, Force: &force,
		}})
	require.NoError(t, err)
	require.Len(t, *resp.(watchlistapi.GetWatchOrder200JSONResponse).Items, 2)

	stored, _, found := watchorder.FindWatchOrderRecord(LoadWatchOrdersOrFail(t, baseDir), "tt990001", 900001, "Example Anime")
	require.True(t, found)
	require.True(t, stored.ManualOrder, "a manual order set mid-walk must survive the refresh")
	require.Equal(t, "true", stored.Overrides["900001"][watchorder.WatchOrderOverrideFieldIgnored],
		"a correction set mid-walk must survive the refresh")
	require.Len(t, stored.Items, 2)
	returned := false
	for _, entry := range stored.Items {
		if uint64(entry.ID) == 900001 {
			require.True(t, entry.Seen, "a seen flag set mid-walk must survive the refresh")
			returned = true
		}
	}
	require.True(t, returned)
}

func TestPatchWatchOrderMutatesOverridesSeenAndOrderAtomically(t *testing.T) {
	setupEventStoreTest(t)
	baseDir := core.GetBaseDir()
	require.NoError(t, app.SaveWatchOrderRecord(baseDir, watchorder.WatchOrderRecord{
		AniListID: 900001, WatchlistID: "tt990001", Title: "Example Anime",
		Items: []watchorder.WatchOrderStoredEntry{
			{ID: 900001, Format: anilist.MediaFormatTv, Section: watchorder.WatchOrderSectionMain},
			{ID: 900002, Format: anilist.MediaFormatTv, Section: watchorder.WatchOrderSectionMain},
		},
	}))
	server := &app.WatchlistServer{}
	patch := func(input watchlistapi.WatchOrderPatchInput) watchlistapi.PatchWatchOrderResponseObject {
		response, err := server.PatchWatchOrder(context.Background(), watchlistapi.PatchWatchOrderRequestObject{Body: &input})
		require.NoError(t, err)
		return response
	}

	field := watchlistapi.WatchOrderPatchInputFieldSeason
	entryID := int64(900002)
	season := "3"
	response := patch(watchlistapi.WatchOrderPatchInput{
		WatchlistId: "tt990001", EntryId: &entryID, Field: &field, Value: &season,
	})
	updated, ok := response.(watchlistapi.PatchWatchOrder200JSONResponse)
	require.True(t, ok, "expected successful patch, got %T", response)
	require.Equal(t, "3", (*updated.Overrides)["900002"][string(watchlistapi.WatchOrderPatchInputFieldSeason)])

	field = watchlistapi.WatchOrderPatchInputFieldIgnored
	ignored := "true"
	response = patch(watchlistapi.WatchOrderPatchInput{
		WatchlistId: "tt990001", EntryId: &entryID, Field: &field, Value: &ignored,
	})
	updated, ok = response.(watchlistapi.PatchWatchOrder200JSONResponse)
	require.True(t, ok)
	require.Equal(t, "true", (*updated.Overrides)["900002"][string(watchlistapi.WatchOrderPatchInputFieldIgnored)])

	field = watchlistapi.WatchOrderPatchInputFieldSeen
	seen := "true"
	response = patch(watchlistapi.WatchOrderPatchInput{
		WatchlistId: "tt990001", EntryId: &entryID, Field: &field, Value: &seen,
	})
	updated, ok = response.(watchlistapi.PatchWatchOrder200JSONResponse)
	require.True(t, ok)
	require.False(t, *updated.ManualOrder)
	var seenEntry bool
	for _, entry := range *updated.Items {
		if entry.Id == entryID {
			seenEntry = entry.Seen != nil && *entry.Seen
		}
	}
	require.True(t, seenEntry)

	order := []int64{900002, 900001}
	response = patch(watchlistapi.WatchOrderPatchInput{WatchlistId: "tt990001", Order: &order})
	updated, ok = response.(watchlistapi.PatchWatchOrder200JSONResponse)
	require.True(t, ok)
	require.True(t, updated.ManualOrder != nil && *updated.ManualOrder)
	require.Equal(t, int64(900002), (*updated.Items)[0].Id)

	stored, _, found := watchorder.FindWatchOrderRecord(LoadWatchOrdersOrFail(t, baseDir), "tt990001", 0, "")
	require.True(t, found)
	require.Equal(t, int64(900002), int64(stored.Items[0].ID))
	require.Equal(t, "3", stored.Overrides["900002"][watchorder.WatchOrderOverrideFieldSeason])
	require.Equal(t, "true", stored.Overrides["900002"][watchorder.WatchOrderOverrideFieldIgnored])
	require.True(t, stored.Items[0].Seen)
	require.True(t, stored.ManualOrder)
}

func TestPatchWatchOrderRejectsInvalidOverrideWithoutWriting(t *testing.T) {
	setupEventStoreTest(t)
	baseDir := core.GetBaseDir()
	require.NoError(t, app.SaveWatchOrderRecord(baseDir, watchorder.WatchOrderRecord{
		WatchlistID: "tt990001", Title: "Show",
		Items: []watchorder.WatchOrderStoredEntry{{ID: 101, Section: watchorder.WatchOrderSectionMain}},
	}))
	before, err := os.ReadFile(watchorder.WatchOrdersFilePath(baseDir))
	require.NoError(t, err)
	field := watchlistapi.WatchOrderPatchInputFieldSeason
	entryID := int64(101)
	badSeason := "-1"
	server := &app.WatchlistServer{}
	response, err := server.PatchWatchOrder(context.Background(), watchlistapi.PatchWatchOrderRequestObject{
		Body: &watchlistapi.WatchOrderPatchInput{
			WatchlistId: "tt990001", EntryId: &entryID, Field: &field, Value: &badSeason,
		},
	})
	require.NoError(t, err)
	_, ok := response.(watchlistapi.PatchWatchOrder400JSONResponse)
	require.True(t, ok, "expected validation error, got %T", response)
	after, err := os.ReadFile(watchorder.WatchOrdersFilePath(baseDir))
	require.NoError(t, err)
	require.Equal(t, before, after, "invalid patches must not partially persist")

	badSeason = "4294967296"
	response, err = server.PatchWatchOrder(context.Background(), watchlistapi.PatchWatchOrderRequestObject{
		Body: &watchlistapi.WatchOrderPatchInput{
			WatchlistId: "tt990001", EntryId: &entryID, Field: &field, Value: &badSeason,
		},
	})
	require.NoError(t, err)
	_, ok = response.(watchlistapi.PatchWatchOrder400JSONResponse)
	require.True(t, ok, "expected out-of-range season rejection, got %T", response)
	after, err = os.ReadFile(watchorder.WatchOrdersFilePath(baseDir))
	require.NoError(t, err)
	require.Equal(t, before, after, "out-of-range patches must not partially persist")
}

func TestGetWatchOrdersReturnsAllStoredRecords(t *testing.T) {
	setupEventStoreTest(t)
	baseDir := core.GetBaseDir()
	require.NoError(t, app.SaveWatchOrderRecord(baseDir, watchorder.WatchOrderRecord{
		AniListID: 1, WatchlistID: "tt1001", Title: "First",
		Items: []watchorder.WatchOrderStoredEntry{{ID: 1, Section: watchorder.WatchOrderSectionMain, Format: anilist.MediaFormatTv}},
	}))
	require.NoError(t, app.SaveWatchOrderRecord(baseDir, watchorder.WatchOrderRecord{
		AniListID: 2, WatchlistID: "tt1002", Title: "Second",
		Items: []watchorder.WatchOrderStoredEntry{{ID: 2, Section: watchorder.WatchOrderSectionMain, Format: anilist.MediaFormatTv}},
	}))
	response, err := (&app.WatchlistServer{}).GetWatchOrders(context.Background(), watchlistapi.GetWatchOrdersRequestObject{})
	require.NoError(t, err)
	orders, ok := response.(watchlistapi.GetWatchOrders200JSONResponse)
	require.True(t, ok)
	require.Len(t, orders, 2)
	require.Equal(t, "First", orders[0].Title)
	require.Equal(t, "Second", orders[1].Title)
	require.NotNil(t, (*orders[0].Items)[0].Season)
}

func TestSetWatchOrderEntryWatchedMutatesLinkedProgress(t *testing.T) {
	setupEventStoreTest(t)
	ctx := context.Background()
	progress, total := uint32(0), uint32(2)
	require.True(t, storage.AddOrUpdateItem(ctx, core.CreateItemPayload{
		ID: "tt991001", Type: core.MediaTypeTV, Title: "Example Anime",
		Progress: &progress, TotalUnits: &total,
	}))
	require.NoError(t, app.SaveWatchOrderRecord(core.GetBaseDir(), watchorder.WatchOrderRecord{
		AniListID: 1, WatchlistID: "tt991001", Title: "Example Anime",
		Items: []watchorder.WatchOrderStoredEntry{
			{ID: 1, TitleEnglish: "Example Anime", Format: anilist.MediaFormatTv, StartDate: "2020-01-01", Section: watchorder.WatchOrderSectionMain},
			{ID: 2, TitleEnglish: "Example Anime Season 2", Format: anilist.MediaFormatTv, StartDate: "2022-01-01", Section: watchorder.WatchOrderSectionMain},
		},
	}))
	watched := true
	response, err := (&app.WatchlistServer{}).SetWatchOrderEntryWatched(ctx, watchlistapi.SetWatchOrderEntryWatchedRequestObject{
		Id: "tt991001", EntryId: 1, Body: &watchlistapi.SetWatchOrderEntryWatchedInput{Watched: watched},
	})
	require.NoError(t, err)
	require.IsType(t, watchlistapi.SetWatchOrderEntryWatched200JSONResponse{}, response)
	item := storage.GetItem("tt991001")
	require.NotNil(t, item)
	require.Equal(t, uint32(1), *item.Progress)
}

// animeWatchOrderCheckCandidate saves one show the sweep may check without a
// stored record: the ANIME tag makes it a candidate on its own.
func animeWatchOrderCheckCandidate(t *testing.T, id, title string) {
	t.Helper()
	storage.SaveItem(core.MediaItem{ID: id, Type: core.MediaTypeTV, Title: title, Tags: &[]string{core.AnimeTag}})
}

// The handler owns the count and failure mapping; the sweep itself is covered by
// the watch-order check tests.
func TestCheckAnimeWatchOrdersEndpointReportsProviderFailures(t *testing.T) {
	stubDefaultAniListEndpoint(t, func(string, uint64, string) (int, string) {
		return 0, `{"errors":[{"message":"graph unavailable"}]}`
	})
	handler, _, _ := setupTestApp(t)
	animeWatchOrderCheckCandidate(t, "tt6100001", "Tagged Anime")

	recorder := doJSON(t, handler, http.MethodPost, "/api/anime/watch-order/check",
		map[string]any{"force": true})
	requireStatus(t, recorder, http.StatusOK)

	response := decodeJSON[watchlistapi.UpdatedCount](t, recorder)
	require.Zero(t, response.UpdatedCount)
	require.NotNil(t, response.FailedCount, "a failed title must be counted")
	require.Equal(t, int64(1), *response.FailedCount)
	require.NotNil(t, response.Failures)
	require.Len(t, *response.Failures, 1)
	require.Contains(t, (*response.Failures)[0], "Tagged Anime", "the failure names the title")
	require.Contains(t, (*response.Failures)[0], "graph unavailable", "and carries the provider's reason")
}

// A second request while a sweep runs is answered at once, and must leave the
// running sweep's guard in place.
func TestCheckAnimeWatchOrdersEndpointDoesNotStackRuns(t *testing.T) {
	var calls atomic.Int32
	stubDefaultAniListEndpoint(t, func(string, uint64, string) (int, string) {
		calls.Add(1)
		return 0, `{"errors":[{"message":"the running sweep should be the only caller"}]}`
	})
	handler, _, _ := setupTestApp(t)
	animeWatchOrderCheckCandidate(t, "tt6100002", "Tagged Anime")

	watchorder.IsAnimeWatchOrderCheckRunning.Store(true)
	t.Cleanup(func() { watchorder.IsAnimeWatchOrderCheckRunning.Store(false) })

	recorder := doJSON(t, handler, http.MethodPost, "/api/anime/watch-order/check", nil)
	requireStatus(t, recorder, http.StatusOK)
	require.Zero(t, calls.Load(), "no provider call: the running sweep owns the work")

	response := decodeJSON[watchlistapi.UpdatedCount](t, recorder)
	require.Zero(t, response.UpdatedCount)
	require.Nil(t, response.FailedCount)
	require.NotContains(t, recorder.Body.String(), "failure", "an empty result names no failures")
	require.True(t, watchorder.IsAnimeWatchOrderCheckRunning.Load(), "the guard is the running sweep's to clear")
}
