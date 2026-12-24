package watchlist

import (
	"context"
	"encoding/json"
	"fmt"
	"io"
	"net/http"
	"net/http/httptest"
	"strings"
	"sync"
	"sync/atomic"
	"testing"
	"time"

	"github.com/actions-bot-builder/dotfiles/watchlistd/anilist"
	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	watchorder "github.com/actions-bot-builder/dotfiles/watchlistd/watchorder"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
	"github.com/stretchr/testify/require"
)

// TestAniListSearchUsesRelevanceOrdering pins the search sort: popularity
// ordering answered "Example Series D" with "Rent-a-Girlfriend", whose
// franchise then replaced the show's watch order.
func TestAniListSearchUsesRelevanceOrdering(t *testing.T) {
	require.Contains(t, anilist.SearchAnime_Operation, "sort: SEARCH_MATCH")
	require.NotContains(t, anilist.SearchAnime_Operation, "POPULARITY_DESC")
}

func stubAniListServer(t *testing.T, fn func(op string, id uint64, body string) (int, string)) *httptest.Server {
	t.Helper()
	server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		body, _ := io.ReadAll(r.Body)
		var req anilistRequest
		_ = json.Unmarshal(body, &req)
		status, resp := fn(req.OperationName, req.Variables.ID, string(body))
		w.Header().Set("Content-Type", "application/json")
		if status != 0 && status != http.StatusOK {
			w.WriteHeader(status)
		}
		_, _ = w.Write([]byte(resp))
	}))
	t.Cleanup(server.Close)
	return server
}

func stubDefaultAniListEndpoint(t *testing.T, fn func(op string, id uint64, body string) (int, string)) {
	t.Helper()
	server := stubAniListServer(t, fn)
	previous := watchorder.DefaultAniListEndpoint
	watchorder.DefaultAniListEndpoint = server.URL
	t.Cleanup(func() { watchorder.DefaultAniListEndpoint = previous })
}

func TestAniListClientSearchAnimeAndReading(t *testing.T) {
	server := stubAniListServer(t, func(op string, _ uint64, _ string) (int, string) {
		switch op {
		case "SearchAnime":
			return 0, `{"data":{"Page":{"media":[{"id":930154,"idMal":930529,"siteUrl":"https://anilist.co/anime/930154","title":{"romaji":"Example Series F","english":"Example Series F"}}]}}}`
		case "SearchReadingMedia":
			return 0, `{"data":{"Page":{"media":[{"id":930013,"format":"MANGA","status":"RELEASING","chapters":376,"volumes":42,"genres":["Action","Fantasy"],"description":"An example traveler explores a distant land.","title":{"romaji":"Example Novel X","english":"Example Novel X"},"coverImage":{"large":"https://img.test/example-novel-x.jpg"},"startDate":{"year":2020,"month":1,"day":8}}]}}}`
		default:
			return 0, `{}`
		}
	})

	client := watchorder.NewAniListClient(server.URL, server.Client())
	ctx := context.Background()

	animeResults, err := client.SearchAnime(ctx, "Example Series F")
	require.NoError(t, err)
	require.Len(t, animeResults, 1)
	require.Equal(t, uint64(930154), animeResults[0].ID)
	require.Equal(t, "Example Series F", animeResults[0].TitleEnglish)

	mangaResults, err := client.SearchReadingMedia(ctx, "Example Novel X", false)
	require.NoError(t, err)
	require.Len(t, mangaResults, 1)
	require.Equal(t, "al:manga:930013", mangaResults[0].ID)
	require.Equal(t, "Example Novel X", mangaResults[0].Title)
	require.Equal(t, "2020-01-08", mangaResults[0].StartDate)
	require.Equal(t, core.MediaStatusRunning, mangaResults[0].Status)
	require.Equal(t, 376, mangaResults[0].Chapters)
}

// airingScheduleFixtureJSON is the live answer for anime 213805: episodes 7..12
// weekly from `first`. Timestamps are relative so the fixture never rots.
func airingScheduleFixtureJSON(first int64) string {
	nodes := make([]string, 0, 6)
	for i := 0; i < 6; i++ {
		at := first + int64(i)*7*24*3600
		nodes = append(nodes, fmt.Sprintf(
			`{"airingAt":%d, "timeUntilAiring":%d, "episode":%d}`, at, at-time.Now().Unix(), 7+i))
	}
	return fmt.Sprintf(`{
	"data": {
		"Media": {
			"id": 213805,
			"idMal": 64534,
			"siteUrl": "https://anilist.co/anime/213805",
			"status": "RELEASING",
			"episodes": null,
			"format": "TV",
			"title": {
				"romaji": "Example Series A Original Season 2",
				"english": "Example Series A Season 2"
			},
			"nextAiringEpisode": {
				"airingAt": %d,
				"timeUntilAiring": %d,
				"episode": 7
			},
			"airingSchedule": {
				"pageInfo": {"total": 6},
				"nodes": [%s]
			}
		}
	}
}`, first, first-time.Now().Unix(), strings.Join(nodes, ","))
}

func TestAniListClientAiringSchedule(t *testing.T) {
	first := time.Now().Add(48 * time.Hour).Unix()
	aired := time.Now().Add(-48 * time.Hour).Unix()
	soon := time.Now().Add(5 * 24 * time.Hour).Unix()
	later := time.Now().Add(9 * 24 * time.Hour).Unix()

	for _, tc := range []struct {
		name    string
		id      uint64
		payload string
		check   func(*testing.T, *watchorder.AniListAiringSchedule)
	}{
		{
			name:    "by id",
			id:      213805,
			payload: airingScheduleFixtureJSON(first),
			check: func(t *testing.T, s *watchorder.AniListAiringSchedule) {
				require.Equal(t, uint64(213805), s.ID)
				require.Equal(t, uint64(64534), s.IDMal)
				require.Equal(t, "Example Series A Season 2", s.Title)
				require.Equal(t, anilist.MediaStatusReleasing, s.Status)
				require.Zero(t, s.Episodes)
				require.NotNil(t, s.Next)
				require.Equal(t, 7, s.Next.Episode)
				require.Equal(t, first, s.Next.AiringAt)
				require.Len(t, s.Upcoming, 6)
				require.Equal(t, 7, s.Upcoming[0].Episode)
				require.Equal(t, 12, s.Upcoming[5].Episode)
				require.Equal(t, first+5*7*24*3600, s.Upcoming[5].AiringAt)
				require.Nil(t, s.LastAired)
			},
		},
		{
			name:    "falls back to first upcoming episode",
			id:      7,
			payload: fmt.Sprintf(`{"data":{"Media":{"id":7,"status":"RELEASING","episodes":12,"title":{"romaji":"R","english":""},"nextAiringEpisode":null,"airingSchedule":{"pageInfo":{"total":2},"nodes":[{"airingAt":%d,"timeUntilAiring":100,"episode":3},{"airingAt":%d,"timeUntilAiring":0,"episode":2}]}}}}`, later, first),
			check: func(t *testing.T, s *watchorder.AniListAiringSchedule) {
				require.Equal(t, "R", s.Title)
				require.Equal(t, 12, s.Episodes)
				require.NotNil(t, s.Next)
				require.Equal(t, 2, s.Next.Episode)
				require.Equal(t, []int{2, 3}, []int{s.Upcoming[0].Episode, s.Upcoming[1].Episode})
			},
		},
		{
			name:    "dates newest aired episode",
			id:      7,
			payload: fmt.Sprintf(`{"data":{"Media":{"id":7,"status":"RELEASING","episodes":12,"title":{"romaji":"R","english":""},"nextAiringEpisode":{"airingAt":%d,"timeUntilAiring":100,"episode":7},"airingSchedule":{"pageInfo":{"total":7},"nodes":[{"airingAt":%d,"timeUntilAiring":0,"episode":6},{"airingAt":%d,"timeUntilAiring":100,"episode":7}]}}}}`, soon, aired, soon),
			check: func(t *testing.T, s *watchorder.AniListAiringSchedule) {
				require.NotNil(t, s.LastAired)
				require.Equal(t, 6, s.LastAired.Episode)
				require.Equal(t, aired, s.LastAired.AiringAt)
				require.Len(t, s.Upcoming, 1)
				require.Equal(t, 7, s.Upcoming[0].Episode)
			},
		},
	} {
		t.Run(tc.name, func(t *testing.T) {
			server := stubAniListServer(t, func(string, uint64, string) (int, string) {
				return 0, tc.payload
			})
			client := watchorder.NewAniListClient(server.URL, server.Client())
			schedule, err := client.FetchAiringSchedule(context.Background(), tc.id, "")
			require.NoError(t, err)
			require.NotNil(t, schedule)
			tc.check(t, schedule)
		})
	}
}

func TestAniListClientAiringScheduleTitleResolution(t *testing.T) {
	fixture := airingScheduleFixtureJSON(time.Now().Add(48 * time.Hour).Unix())
	const match = `{"data":{"Page":{"media":[{"id":213805,"idMal":64534,"siteUrl":"https://anilist.co/anime/213805","title":{"romaji":"Example Series A Original Season 2","english":"Example Series A Season 2"}}]}}}`

	for _, tc := range []struct {
		name         string
		searchBody   string
		title        string
		wantNil      bool
		wantErr      bool
		wantSearched bool
	}{
		{"exact match", match, "Example Series A Season 2", false, false, true},
		{"no results", `{"data":{"Page":{"media":[]}}}`, "No Such Anime", true, false, true},
		{"blank title", `{"data":{"Page":{"media":[]}}}`, "   ", false, true, false},
	} {
		t.Run(tc.name, func(t *testing.T) {
			searched := false
			server := stubAniListServer(t, func(op string, _ uint64, _ string) (int, string) {
				if op == "SearchAnime" {
					searched = true
					return 0, tc.searchBody
				}
				return 0, fixture
			})
			client := watchorder.NewAniListClient(server.URL, server.Client())
			schedule, err := client.FetchAiringSchedule(context.Background(), 0, tc.title)
			if tc.wantErr {
				require.Error(t, err)
				return
			}
			require.NoError(t, err)
			require.Equal(t, tc.wantSearched, searched)
			if tc.wantNil {
				require.Nil(t, schedule)
				return
			}
			require.NotNil(t, schedule)
			require.Equal(t, uint64(213805), schedule.ID)
			require.Equal(t, 7, schedule.Next.Episode)
		})
	}
}

func TestAniListClientCachesTitleResolutionAndAiringSchedule(t *testing.T) {
	fixture := airingScheduleFixtureJSON(time.Now().Add(48 * time.Hour).Unix())
	var searches, schedules atomic.Int32
	server := stubAniListServer(t, func(op string, _ uint64, _ string) (int, string) {
		switch op {
		case "SearchAnime":
			searches.Add(1)
			return 0, `{"data":{"Page":{"media":[{"id":213805,"idMal":64534,"title":{"romaji":"Example Series A Original Season 2","english":"Example Series A Season 2"}}]}}}`
		case "AnimeAiringSchedule":
			schedules.Add(1)
			return 0, fixture
		}
		return 0, `{"data":{}}`
	})
	client := watchorder.NewAniListClient(server.URL, server.Client())

	for i := 0; i < 2; i++ {
		schedule, err := client.FetchAiringSchedule(context.Background(), 0, "Example Series A Season 2")
		require.NoError(t, err)
		require.NotNil(t, schedule)
		require.Equal(t, uint64(213805), schedule.ID)
	}
	require.Equal(t, int32(1), searches.Load(), "title -> id must be cached")
	require.Equal(t, int32(1), schedules.Load(), "schedule must be cached")
}

func TestAniListClientCachesUnmatchedTitleLookup(t *testing.T) {
	var searches atomic.Int32
	server := stubAniListServer(t, func(op string, _ uint64, _ string) (int, string) {
		if op == "SearchAnime" {
			searches.Add(1)
			return 0, `{"data":{"Page":{"media":[]}}}`
		}
		return 0, `{"data":{}}`
	})
	client := watchorder.NewAniListClient(server.URL, server.Client())

	for i := 0; i < 2; i++ {
		schedule, err := client.FetchAiringSchedule(context.Background(), 0, "No Such Anime")
		require.NoError(t, err)
		require.Nil(t, schedule)
	}
	require.Equal(t, int32(1), searches.Load(), "a negative title lookup is cached")
}

func TestAniListClientCoalescesConcurrentAiringLookups(t *testing.T) {
	fixture := airingScheduleFixtureJSON(time.Now().Add(48 * time.Hour).Unix())
	var searches, schedules atomic.Int32
	started := make(chan struct{})
	release := make(chan struct{})
	var once sync.Once
	server := stubAniListServer(t, func(op string, _ uint64, _ string) (int, string) {
		switch op {
		case "SearchAnime":
			searches.Add(1)
			return 0, `{"data":{"Page":{"media":[{"id":213805,"idMal":64534,"title":{"romaji":"Example Series A Original Season 2","english":"Example Series A Season 2"}}]}}}`
		case "AnimeAiringSchedule":
			if schedules.Add(1) == 1 {
				once.Do(func() { close(started) })
				<-release
			}
			return 0, fixture
		}
		return 0, `{"data":{}}`
	})
	client := watchorder.NewAniListClient(server.URL, server.Client())

	const callers = 4
	var wg sync.WaitGroup
	results := make([]*watchorder.AniListAiringSchedule, callers)
	errs := make([]error, callers)
	for i := 0; i < callers; i++ {
		wg.Add(1)
		go func(i int) {
			defer wg.Done()
			results[i], errs[i] = client.FetchAiringSchedule(context.Background(), 0, "Example Series A Season 2")
		}(i)
	}
	<-started
	time.Sleep(50 * time.Millisecond)
	close(release)
	wg.Wait()

	for i := 0; i < callers; i++ {
		require.NoError(t, errs[i])
		require.NotNil(t, results[i])
		require.Equal(t, uint64(213805), results[i].ID)
	}
	require.Equal(t, int32(1), searches.Load())
	require.Equal(t, int32(1), schedules.Load())
}

func TestGetAnimeAiringHandler(t *testing.T) {
	fixtureJSON := airingScheduleFixtureJSON(time.Now().Add(48 * time.Hour).Unix())
	fixture := stubAniListServer(t, func(string, uint64, string) (int, string) {
		return 0, fixtureJSON
	})
	server := newWatchOrderTestServer(t, watchorder.NewAniListClient(fixture.URL, fixture.Client()))

	id := int64(213805)
	response, err := server.GetAnimeAiring(context.Background(),
		watchlistapi.GetAnimeAiringRequestObject{Params: watchlistapi.GetAnimeAiringParams{Id: &id}})
	require.NoError(t, err)

	ok, isOK := response.(watchlistapi.GetAnimeAiring200JSONResponse)
	require.True(t, isOK, "expected a 200 response, got %T", response)
	require.Equal(t, int64(213805), ok.Id)
	require.Equal(t, "Example Series A Season 2", ok.Title)
	require.NotNil(t, ok.Next)
	require.Equal(t, 7, ok.Next.Episode)
	require.NotNil(t, ok.Upcoming)
	require.Len(t, *ok.Upcoming, 6)

	empty, err := server.GetAnimeAiring(context.Background(),
		watchlistapi.GetAnimeAiringRequestObject{Params: watchlistapi.GetAnimeAiringParams{}})
	require.NoError(t, err)
	badGateway, isBadGateway := empty.(watchlistapi.GetAnimeAiring502JSONResponse)
	require.True(t, isBadGateway, "expected a 502 response, got %T", empty)
	require.Equal(t, string(core.ApiErrorInvalidQuery), badGateway.Code)
}

// A title AniList does not know is reported as a miss, not as an empty schedule
// for whatever show happened to answer, and not as an outage.
func TestGetAnimeAiringHandlerReportsAnUnmatchedTitle(t *testing.T) {
	fixture := stubAniListServer(t, func(string, uint64, string) (int, string) {
		return 0, `{"data":{"Page":{"media":[]}}}`
	})
	server := newWatchOrderTestServer(t, watchorder.NewAniListClient(fixture.URL, fixture.Client()))

	title := "Nothing Like It"
	response, err := server.GetAnimeAiring(context.Background(),
		watchlistapi.GetAnimeAiringRequestObject{Params: watchlistapi.GetAnimeAiringParams{Title: &title}})
	require.NoError(t, err)

	badGateway, isBadGateway := response.(watchlistapi.GetAnimeAiring502JSONResponse)
	require.True(t, isBadGateway, "expected a 502 response, got %T", response)
	require.Equal(t, string(core.ApiErrorAnilistNotFound), badGateway.Code)
}

func TestGetAnimeAiringHandlerReportsAniListFailures(t *testing.T) {
	fixture := stubAniListServer(t, func(string, uint64, string) (int, string) {
		return 0, `{"errors":[{"message":"Too many requests"}]}`
	})
	server := newWatchOrderTestServer(t, watchorder.NewAniListClient(fixture.URL, fixture.Client()))

	id := int64(213805)
	response, err := server.GetAnimeAiring(context.Background(),
		watchlistapi.GetAnimeAiringRequestObject{Params: watchlistapi.GetAnimeAiringParams{Id: &id}})
	require.NoError(t, err)

	badGateway, isBadGateway := response.(watchlistapi.GetAnimeAiring502JSONResponse)
	require.True(t, isBadGateway, "expected a 502 response, got %T", response)
	require.Equal(t, string(core.ApiErrorAniList), badGateway.Code)
	require.Contains(t, badGateway.Message, "Too many requests")
}

// anilistRequest is the part of a GraphQL request the fake server routes on.
type anilistRequest struct {
	OperationName string `json:"operationName"`
	Variables     struct {
		ID uint64 `json:"id"`
	} `json:"variables"`
}

func decodeAniListRequest(t *testing.T, body []byte) anilistRequest {
	t.Helper()
	var request anilistRequest
	require.NoError(t, json.Unmarshal(body, &request))
	return request
}

// Example Series D vs Rent-a-Girlfriend is the live regression this suite
// guards: AniList ranks the far more popular Rent-a-Girlfriend first when the
// search is sorted by popularity, and the two shows share the "Kanojo" name and
// the "girlfriend" word, so only the actual titles may decide the match.
const girlfriendGirlfriendSearchJSON = `{"data":{"Page":{"media":[
	{"id":113813,"idMal":40839,"siteUrl":"https://anilist.co/anime/113813",
	 "title":{"romaji":"Kanojo, Okarishimasu","english":"Rent-a-Girlfriend"},
	 "synonyms":["Rent-a-Girlfriend"]},
	{"id":126192,"idMal":43969,"siteUrl":"https://anilist.co/anime/126192",
	 "title":{"romaji":"Example Series D","english":"Example Series D"},
	 "synonyms":["Example Series D"]}
]}}}`

func girlfriendRelationsJSON(id int, romaji, english string, sequelID int, sequelRomaji, sequelEnglish string) string {
	return fmt.Sprintf(`{"data":{"Media":{
		"id":%d,
		"idMal":1,
		"siteUrl":"https://anilist.co/anime/%d",
		"title":{"romaji":%q,"english":%q},
		"format":"TV",
		"episodes":12,
		"status":"FINISHED",
		"startDate":{"year":2021,"month":4,"day":1},
		"coverImage":{"large":"https://img.test/%d.jpg"},
		"relations":{"edges":[{"relationType":"SEQUEL","node":{
			"id":%d,
			"idMal":2,
			"siteUrl":"https://anilist.co/anime/%d",
			"title":{"romaji":%q,"english":%q},
			"format":"TV",
			"episodes":12,
			"status":"FINISHED",
			"startDate":{"year":2022,"month":7,"day":1},
			"coverImage":{"large":"https://img.test/%d.jpg"}
		}}]}
	}}}`,
		id, id, romaji, english, id,
		sequelID, sequelID, sequelRomaji, sequelEnglish, sequelID)
}

func TestAniListClientWatchOrderResolution(t *testing.T) {
	rentRel := girlfriendRelationsJSON(113813, "Kanojo, Okarishimasu", "Rent-a-Girlfriend", 124410, "Kanojo, Okarishimasu 2nd Season", "Rent-a-Girlfriend Season 2")
	gfRel := girlfriendRelationsJSON(126192, "Example Series D", "Example Series D", 154692, "Example Series D Season 2", "Example Series D Season 2")
	tengokuRel := girlfriendRelationsJSON(155783, "Tengoku Daimakyou", "Tengoku Daimakyo", 186540, "Tengoku Daimakyou PV", "Tengoku Daimakyou PV")

	for _, tc := range []struct {
		name            string
		anilistID       uint64
		title           string
		searchJSON      string
		relations       map[uint64]string
		wantErr         error
		wantSelectedID  uint64
		wantMainIDs     []uint64
		wantSearched    bool
		wantNoSearch    bool
		wantNoRelations bool
	}{
		{
			// A record can be stored without a title; the id alone must still walk
			// the franchise instead of falling into a title search that cannot work.
			name:           "stored id without a title keeps the id",
			anilistID:      126192,
			relations:      map[uint64]string{126192: gfRel},
			wantSelectedID: 126192,
			wantMainIDs:    []uint64{126192, 154692},
			wantNoSearch:   true,
		},
		{
			name:           "replaces unrelated stored id",
			anilistID:      113813,
			title:          "Example Series D",
			searchJSON:     girlfriendGirlfriendSearchJSON,
			relations:      map[uint64]string{113813: rentRel, 126192: gfRel},
			wantSelectedID: 126192,
			wantMainIDs:    []uint64{126192, 154692},
			wantSearched:   true,
		},
		{
			name:            "rejects unrelated search hit",
			title:           "Example Series D",
			searchJSON:      `{"data":{"Page":{"media":[{"id":113813,"title":{"romaji":"Kanojo, Okarishimasu","english":"Rent-a-Girlfriend"}}]}}}`,
			relations:       map[uint64]string{113813: rentRel},
			wantErr:         core.ErrAniListTitleMissing,
			wantNoRelations: true,
		},
		{
			name:           "matches synonyms",
			title:          "Heavenly Delusion",
			searchJSON:     `{"data":{"Page":{"media":[{"id":155783,"title":{"romaji":"Tengoku Daimakyou","english":"Tengoku Daimakyo"},"synonyms":["Heavenly Delusion"]}]}}}`,
			relations:      map[uint64]string{155783: tengokuRel},
			wantSelectedID: 155783,
		},
	} {
		t.Run(tc.name, func(t *testing.T) {
			searches, relationFetches := 0, 0
			server := stubAniListServer(t, func(op string, id uint64, _ string) (int, string) {
				switch op {
				case "SearchAnime":
					searches++
					return 0, tc.searchJSON
				case "MediaRelations":
					relationFetches++
					if body, ok := tc.relations[id]; ok {
						return 0, body
					}
					return 0, `{"data":{"Media":null}}`
				default:
					return 0, `{}`
				}
			})
			client := watchorder.NewAniListClient(server.URL, server.Client())
			timeline, err := client.FetchWatchOrderGraph(context.Background(), tc.anilistID, tc.title)
			if tc.wantErr != nil {
				require.ErrorIs(t, err, tc.wantErr)
				require.Nil(t, timeline)
				if tc.wantNoRelations {
					require.Zero(t, relationFetches)
				}
				return
			}
			require.NoError(t, err)
			require.NotNil(t, timeline)
			require.Equal(t, tc.wantSelectedID, timeline.Selected.ID)
			if tc.wantSearched {
				require.Positive(t, searches)
			}
			if tc.wantNoSearch {
				require.Zero(t, searches, "the stored id must be used as-is")
			}
			if len(tc.wantMainIDs) > 0 {
				var gotIDs []uint64
				for _, node := range timeline.MainStoryline {
					gotIDs = append(gotIDs, node.ID)
				}
				require.Equal(t, tc.wantMainIDs, gotIDs)
			}
		})
	}
}

func TestAniListClientWatchOrderTraversesLongMainline(t *testing.T) {
	const firstID = uint64(1000)
	const nodeCount = 32
	fetched := make(map[uint64]int)

	server := stubAniListServer(t, func(_ string, id uint64, _ string) (int, string) {
		fetched[id]++
		var edges []string
		if id > firstID {
			edges = append(edges, fmt.Sprintf(`{"relationType":"PREQUEL","node":%s}`, watchOrderNodeJSON(id-1, "TV")))
		}
		if id < firstID+nodeCount-1 {
			edges = append(edges, fmt.Sprintf(`{"relationType":"SEQUEL","node":%s}`, watchOrderNodeJSON(id+1, "TV")))
		}
		if id == firstID {
			edges = append(edges, fmt.Sprintf(`{"relationType":"ADAPTATION","node":%s}`, watchOrderNodeJSON(9000, "MANGA")))
		}
		return 0, fmt.Sprintf(`{"data":{"Media":{"id":%d,"title":{"romaji":"Long Franchise","english":"Long Franchise"},"format":"TV","startDate":{"year":2020,"month":1,"day":1},"relations":{"edges":[%s]}}}}`,
			id, strings.Join(edges, ","))
	})

	client := watchorder.NewAniListClient(server.URL, server.Client())
	timeline, err := client.FetchWatchOrderGraph(context.Background(), firstID, "Long Franchise")
	require.NoError(t, err)
	require.NotNil(t, timeline)
	require.Len(t, timeline.MainStoryline, nodeCount)
	require.Equal(t, firstID+nodeCount-1, timeline.MainStoryline[nodeCount-1].ID)
	require.Len(t, fetched, nodeCount, "each connected mainline node is fetched once")
	require.Len(t, timeline.ReadingSources, 1)
	require.Equal(t, uint64(9000), timeline.ReadingSources[0].ID)
	require.Zero(t, fetched[9000], "adaptation media is not recursively traversed")
}

func TestAniListClientWatchOrderTraversesAlternativeTimeline(t *testing.T) {
	const rootID = uint64(1000)
	const alternativeID = uint64(2000)
	const sequelID = uint64(2001)
	fetched := make(map[uint64]int)

	server := stubAniListServer(t, func(_ string, id uint64, _ string) (int, string) {
		fetched[id]++
		var edges []string
		switch id {
		case rootID:
			edges = append(edges, fmt.Sprintf(`{"relationType":"PARENT","node":%s}`, watchOrderNodeJSON(alternativeID, "TV")))
			edges = append(edges, fmt.Sprintf(`{"relationType":"ALTERNATIVE","node":%s}`, watchOrderNodeJSON(alternativeID, "TV")))
		case alternativeID:
			edges = append(edges, fmt.Sprintf(`{"relationType":"SEQUEL","node":%s}`, watchOrderNodeJSON(sequelID, "MOVIE")))
		case sequelID:
			edges = append(edges, fmt.Sprintf(`{"relationType":"PREQUEL","node":%s}`, watchOrderNodeJSON(alternativeID, "TV")))
		}
		return 0, fmt.Sprintf(`{"data":{"Media":{"id":%d,"title":{"romaji":"Branch Franchise","english":"Branch Franchise"},"format":"TV","startDate":{"year":2020,"month":1,"day":1},"relations":{"edges":[%s]}}}}`,
			id, strings.Join(edges, ","))
	})

	client := watchorder.NewAniListClient(server.URL, server.Client())
	timeline, err := client.FetchWatchOrderGraph(context.Background(), rootID, "Branch Franchise")
	require.NoError(t, err)
	require.NotNil(t, timeline)
	require.Len(t, timeline.MainStoryline, 1)
	require.Equal(t, rootID, timeline.MainStoryline[0].ID)
	require.Len(t, timeline.Alternatives, 2)
	require.Equal(t, []uint64{alternativeID, sequelID}, []uint64{
		timeline.Alternatives[0].ID, timeline.Alternatives[1].ID,
	})
	require.Empty(t, timeline.SideStories,
		"an explicit alternative-continuity relation takes precedence over a parent edge")
	require.Equal(t, 1, fetched[alternativeID])
	require.Equal(t, 1, fetched[sequelID])
}

func watchOrderNodeJSON(id uint64, format string) string {
	return fmt.Sprintf(`{"id":%d,"title":{"romaji":"Long Franchise","english":"Long Franchise"},"format":%q,"startDate":{"year":2020,"month":1,"day":1}}`, id, format)
}

func TestAniListClientRecommendations(t *testing.T) {
	server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		w.Header().Set("Content-Type", "application/json")
		_, _ = w.Write([]byte(`{
			"data": {
				"Media": {
					"id": 930154,
					"recommendations": {
						"nodes": [
							{
								"rating": 150,
								"mediaRecommendation": {
									"id": 930061,
									"idMal": 930061,
									"siteUrl": "https://anilist.co/anime/930061",
									"averageScore": 90,
									"format": "TV",
									"genres": ["Action", "Adventure"],
									"title": {
										"romaji": "Example Series R Original",
										"english": "Example Series R"
									},
									"coverImage": {
										"large": "https://img.test/hxh.jpg",
										"medium": "https://img.test/hxh_med.jpg"
									}
								}
							}
						]
					}
				}
			}
		}`))
	}))
	t.Cleanup(server.Close)

	client := watchorder.NewAniListClient(server.URL, server.Client())
	recs, err := client.FetchRecommendations(context.Background(), 930154)
	require.NoError(t, err)
	require.Len(t, recs, 1)
	require.Equal(t, uint64(930061), recs[0].ID)
	require.Equal(t, "Example Series R", recs[0].Title)
	require.Equal(t, 90, recs[0].AverageScore)
	require.Equal(t, "https://img.test/hxh.jpg", recs[0].CoverImageURL)
	require.Equal(t, []string{"Action", "Adventure"}, recs[0].Genres)
}

// Reopening the dialog must not spend two paced AniList requests again.
func TestAniListClientCachesRecommendations(t *testing.T) {
	requests := 0
	server := stubAniListServer(t, func(string, uint64, string) (int, string) {
		requests++
		return 0, `{"data":{"Media":{"id":930154,"recommendations":{"nodes":[
			{"rating":150,"mediaRecommendation":{"id":930061,"averageScore":90,"genres":["Action"],"title":{"english":"Example Series R"}}}
		]}}}}`
	})

	client := watchorder.NewAniListClient(server.URL, server.Client())
	first, err := client.FetchRecommendations(context.Background(), 930154)
	require.NoError(t, err)
	require.Len(t, first, 1)

	// The cached answer is a copy: a caller editing it must not edit the cache.
	first[0].Genres[0] = "Mutated"
	first[0].Title = "Mutated"

	second, err := client.FetchRecommendations(context.Background(), 930154)
	require.NoError(t, err)
	require.Len(t, second, 1)
	require.Equal(t, "Example Series R", second[0].Title)
	require.Equal(t, []string{"Action"}, second[0].Genres)
	require.Equal(t, 1, requests)
}

// AniList leaves the English title empty on many manga, and the status enum is
// AniList's own: both have to be translated before the app sees the result.
func TestAniListClientSearchReadingMapsTitlesAndStatuses(t *testing.T) {
	fixture := stubAniListServer(t, func(string, uint64, string) (int, string) {
		return 0, `{"data":{"Page":{"media":[
			{"id":11,"title":{"english":"Example Novel X","romaji":"Example Novel X"},"status":"RELEASING","format":"MANGA","startDate":{"year":1989,"month":10,"day":26},"chapters":380,"volumes":42},
			{"id":12,"title":{"english":"","romaji":"Example Series F"},"status":"NOT_YET_RELEASED","format":"MANGA"}
		]}}}`
	})
	client := watchorder.NewAniListClient(fixture.URL, fixture.Client())

	results, err := client.SearchReadingMedia(context.Background(), "example-novel-x", false)
	require.NoError(t, err)
	require.Len(t, results, 2)

	require.Equal(t, core.ProviderPrefixAniListManga+"11", results[0].ID)
	require.Equal(t, "Example Novel X", results[0].Title)
	require.Equal(t, core.MediaStatusRunning, results[0].Status)
	require.Equal(t, "1989-10-26", results[0].StartDate)
	require.Equal(t, 380, results[0].Chapters)

	require.Equal(t, "Example Series F", results[1].Title, "a manga without an English title falls back to the romaji one")
	require.Equal(t, core.MediaStatusUpcoming, results[1].Status)
}

func TestAniListClientSearchReadingTreatsMissingMediaAsNoResults(t *testing.T) {
	fixture := stubAniListServer(t, func(string, uint64, string) (int, string) {
		return 0, `{"data":{"Page":{"media":null}}}`
	})
	client := watchorder.NewAniListClient(fixture.URL, fixture.Client())

	results, err := client.SearchReadingMedia(context.Background(), "nothing", true)
	require.NoError(t, err)
	require.Nil(t, results)
}
