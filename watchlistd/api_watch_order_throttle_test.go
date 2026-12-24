package watchlist

import (
	"context"
	"encoding/json/v2"
	"fmt"
	"io"
	"net/http"
	"net/http/httptest"
	"os"
	"strings"
	"sync"
	"testing"
	"time"

	app "github.com/actions-bot-builder/dotfiles/watchlistd/app"
	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	watchorder "github.com/actions-bot-builder/dotfiles/watchlistd/watchorder"
	"github.com/stretchr/testify/require"
)

// This synthetic fixture exercises supported watch-order shapes: ids as strings,
// mixed sections (main/reading/side/alternative) and reading rows that only
// survive a refresh when their ADAPTATION edge is walked.
const syntheticWatchOrdersJSON = `{"orders":{
  "tt9000003": {
    "anilist_id": "930015",
    "items": [
      {"anchor_id":"0","cover_image":"https://images.example/example-series-e-reading.png","episodes":0,"format":"MANGA","id":"930013","id_mal":"930014","new":false,"section":"reading","site_url":"https://anilist.co/manga/930013","start_date":"2020-01-02","status":"FINISHED","title_english":"Example Series E","title_romaji":"Example Series E"},
      {"anchor_id":"0","cover_image":"https://images.example/example-series-e-cover.png","episodes":26,"format":"TV","id":"930015","id_mal":"930015","new":false,"section":"main","site_url":"https://anilist.co/anime/930015","start_date":"2020-01-03","status":"FINISHED","title_english":"Example Series E","title_romaji":"Example Series E"},
      {"anchor_id":"0","cover_image":"https://images.example/example-series-e-side-story.png","episodes":2,"format":"OVA","id":"930016","id_mal":"930016","new":false,"section":"alternative","site_url":"https://anilist.co/anime/930016","start_date":"2020-01-04","status":"FINISHED","title_english":"Example Series E Side Story","title_romaji":"Example Series E Side Story"}
    ],
    "last_checked_at": "2020-11-10T12:00:00Z",
    "title": "Example Series E",
    "watchlist_id": "tt9000003"
  },
  "tt9000004": {
    "anilist_id": "930017",
    "items": [
      {"anchor_id":"0","cover_image":"https://images.example/example-series-j-cover.png","episodes":19,"format":"TV","id":"930017","id_mal":"930017","new":false,"section":"main","site_url":"https://anilist.co/anime/930017","start_date":"2020-01-05","status":"FINISHED","title_english":"Example Series J","title_romaji":"Example Series J"},
      {"anchor_id":"930017","cover_image":"https://images.example/example-series-j-side-story.png","episodes":1,"format":"SPECIAL","id":"930018","id_mal":"930019","new":false,"section":"side","site_url":"https://anilist.co/anime/930018","start_date":"2020-01-06","status":"FINISHED","title_english":"Example Series J Side Story","title_romaji":"Example Series J Side Story"},
      {"anchor_id":"930017","cover_image":"https://images.example/example-series-j-special.png","episodes":10,"format":"OVA","id":"930020","id_mal":"930021","new":false,"section":"side","site_url":"https://anilist.co/anime/930020","start_date":"2020-01-07","status":"FINISHED","title_english":"Example Series J Special","title_romaji":"Example Series J Special"}
    ],
    "last_checked_at": "2020-11-10T12:00:01Z",
    "title": "Example Series J",
    "watchlist_id": "tt9000004"
  }
}}`

const (
	exampleSeriesEID     = "tt9000003"
	exampleSeriesEName   = "Example Series E"
	exampleSeriesJID     = "tt9000004"
	exampleSeriesJName   = "Example Series J"
	exampleSeriesERootID = 930015
)

func syntheticWatchOrder(t *testing.T, watchlistID string) watchorder.WatchOrderRecord {
	t.Helper()
	var container watchorder.WatchOrdersContainer
	require.NoError(t, json.Unmarshal([]byte(syntheticWatchOrdersJSON), &container))
	record, ok := container.Orders[watchlistID]
	require.True(t, ok, "fixture has no record for %s", watchlistID)
	require.NotEmpty(t, record.Items)
	return record
}

// syntheticWatchOrderChecked stores the synthetic record with a chosen check time, which
// is what the throttle must never overwrite on its own.
func syntheticWatchOrderChecked(t *testing.T, watchlistID string, checked time.Time) watchorder.WatchOrderRecord {
	t.Helper()
	record := syntheticWatchOrder(t, watchlistID)
	record.LastCheckedAt = &checked
	require.NoError(t, app.SaveWatchOrderRecord(core.GetBaseDir(), record))
	return record
}

// corruptWatchOrder is the shape of the Example Series D bug: the right
// watchlist item, the records of another show.
func corruptWatchOrder(t *testing.T, rowsWatchlistID, itemWatchlistID, itemTitle string, checked time.Time) watchorder.WatchOrderRecord {
	t.Helper()
	record := syntheticWatchOrder(t, rowsWatchlistID)
	record.WatchlistID = itemWatchlistID
	record.Title = itemTitle
	record.LastCheckedAt = &checked
	require.NoError(t, app.SaveWatchOrderRecord(core.GetBaseDir(), record))
	return record
}

type stubShow struct {
	id      uint64
	romaji  string
	english string
}

var (
	exampleSeriesERoot      = stubShow{id: 930015, romaji: "Example Series E", english: "Example Series E"}
	exampleSeriesEReading   = stubShow{id: 930013, romaji: "Example Series E", english: "Example Series E"}
	exampleSeriesESideStory = stubShow{id: 930016, romaji: "Example Series E Side Story", english: "Example Series E Side Story"}
	exampleSeriesJRoot      = stubShow{id: 930017, romaji: "Example Series J", english: "Example Series J"}
	exampleSeriesJSpecial   = stubShow{id: 930018, romaji: "Example Series J Side Story", english: "Example Series J Side Story"}
	exampleSeriesJOVA       = stubShow{id: 930020, romaji: "Example Series J Special", english: "Example Series J Special"}
)

func searchResponseJSON(show stubShow) string {
	return fmt.Sprintf(`{"data":{"Page":{"media":[{"id":%d,"idMal":%d,`+
		`"siteUrl":"https://anilist.co/anime/%d","title":{"romaji":%q,"english":%q},`+
		`"synonyms":[%q]}]}}}`,
		show.id, show.id, show.id, show.romaji, show.english, show.english)
}

func edgeJSON(relationType string, node stubShow, format string) string {
	return fmt.Sprintf(`{"relationType":%q,"node":{"id":%d,"idMal":%d,`+
		`"siteUrl":"https://anilist.co/anime/%d","title":{"romaji":%q,"english":%q},`+
		`"format":%q,"status":"FINISHED","startDate":{"year":2020,"month":1,"day":5}}}`,
		relationType, node.id, node.id, node.id, node.romaji, node.english, format)
}

func relationsResponseJSON(root stubShow, format string, edges ...string) string {
	return fmt.Sprintf(`{"data":{"Media":{"id":%d,"idMal":%d,`+
		`"siteUrl":"https://anilist.co/anime/%d","title":{"romaji":%q,"english":%q},`+
		`"format":%q,"status":"FINISHED","startDate":{"year":1999,"month":10,"day":8},`+
		`"relations":{"edges":[%s]}}}}`,
		root.id, root.id, root.id, root.romaji, root.english, format, strings.Join(edges, ","))
}

// Graphs mirror the synthetic fixture: its reading row is reachable through an
// ADAPTATION edge, which is why a refresh keeps it instead of dropping it.
var syntheticAniListGraphs = map[uint64]string{
	exampleSeriesERootID: relationsResponseJSON(
		exampleSeriesERoot, "TV",
		edgeJSON("ADAPTATION", exampleSeriesEReading, "MANGA"),
		edgeJSON("SIDE_STORY", exampleSeriesESideStory, "OVA"),
	),
	exampleSeriesJRoot.id: relationsResponseJSON(
		exampleSeriesJRoot, "TV",
		edgeJSON("SIDE_STORY", exampleSeriesJSpecial, "SPECIAL"),
		edgeJSON("SIDE_STORY", exampleSeriesJOVA, "OVA"),
	),
}

// aniListStub counts the AniList round trips so a throttle case can assert "no
// request at all" rather than "no visible change".
type aniListStub struct {
	mu            sync.Mutex
	searches      int
	relations     map[uint64]int
	failing       bool
	searchShows   []stubShow
	relationsJSON map[uint64]string
}

func (s *aniListStub) searchCount() int {
	s.mu.Lock()
	defer s.mu.Unlock()
	return s.searches
}

func (s *aniListStub) relationCount(id uint64) int {
	s.mu.Lock()
	defer s.mu.Unlock()
	return s.relations[id]
}

func (s *aniListStub) totalRelationCount() int {
	s.mu.Lock()
	defer s.mu.Unlock()
	total := 0
	for _, count := range s.relations {
		total += count
	}
	return total
}

func (s *aniListStub) client(t *testing.T) *watchorder.AniListClient {
	t.Helper()
	endpoint := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		body, _ := io.ReadAll(r.Body)
		var request anilistRequest
		_ = json.Unmarshal(body, &request)

		s.mu.Lock()
		switch request.OperationName {
		case "SearchAnime":
			s.searches++
		case "MediaRelations":
			s.relations[request.Variables.ID]++
		}
		failing := s.failing
		s.mu.Unlock()

		if failing {
			w.WriteHeader(http.StatusInternalServerError)
			_, _ = w.Write([]byte(`{"errors":[{"message":"AniList is rate limited"}]}`))
			return
		}
		w.Header().Set("Content-Type", "application/json")
		switch request.OperationName {
		case "SearchAnime":
			for _, show := range s.searchShows {
				if strings.Contains(string(body), show.english) || strings.Contains(string(body), show.romaji) {
					_, _ = w.Write([]byte(searchResponseJSON(show)))
					return
				}
			}
			_, _ = w.Write([]byte(`{"data":{"Page":{"media":[]}}}`))
		case "MediaRelations":
			graph, ok := s.relationsJSON[request.Variables.ID]
			if !ok {
				_, _ = w.Write([]byte(`{"data":{"Media":null}}`))
				return
			}
			_, _ = w.Write([]byte(graph))
		default:
			_, _ = w.Write([]byte(`{}`))
		}
	}))
	t.Cleanup(endpoint.Close)
	return watchorder.NewAniListClient(endpoint.URL, endpoint.Client())
}

func newRealAniListStub(t *testing.T) (*watchorder.AniListClient, *aniListStub) {
	t.Helper()
	stub := &aniListStub{
		relations:     map[uint64]int{},
		searchShows:   []stubShow{exampleSeriesERoot, exampleSeriesJRoot},
		relationsJSON: syntheticAniListGraphs,
	}
	return stub.client(t), stub
}

func newWatchOrderTestServer(t *testing.T, client *watchorder.AniListClient) *app.WatchlistServer {
	t.Helper()
	server := &app.WatchlistServer{AnilistClient: client}
	server.AnilistOnce.Do(func() {}) // keep the injected client
	return server
}

// fetchTestWatchOrder mirrors the daemon's per-show endpoint without the JSON
// envelope, so a case can assert the record and the error it produced.
func fetchTestWatchOrder(t *testing.T, server *app.WatchlistServer, title, watchlistID string, force bool) (watchorder.WatchOrderRecord, error) {
	t.Helper()
	return server.FetchOrGetWatchOrder(context.Background(), title, watchlistID, force)
}

func requireTitleOutcome(t *testing.T, want bool, err error) {
	t.Helper()
	if want {
		require.ErrorIs(t, err, core.ErrAniListTitleMissing,
			"a throttled miss must still look like a per-title outcome: %v", err)
		return
	}
	require.NoError(t, err)
}

func TestWatchOrderLookupKey(t *testing.T) {
	cases := []struct {
		name string
		a    [2]string
		b    [2]string
		same bool
	}{
		{
			name: "case and padding are the same show",
			a:    [2]string{exampleSeriesEID, exampleSeriesEName},
			b:    [2]string{" " + strings.ToUpper(exampleSeriesEID) + " ", "  " + strings.ToLower(exampleSeriesEName)},
			same: true,
		},
		{
			name: "a renamed item is a new lookup",
			a:    [2]string{exampleSeriesEID, exampleSeriesEName},
			b:    [2]string{exampleSeriesEID, "Example Series E (TV Series 1999)"},
			same: false,
		},
		{
			name: "two shows with one title do not share a stamp",
			a:    [2]string{exampleSeriesEID, exampleSeriesEName},
			b:    [2]string{exampleSeriesJID, exampleSeriesEName},
			same: false,
		},
		{
			name: "a title-only lookup is not the item's lookup",
			a:    [2]string{exampleSeriesEID, exampleSeriesEName},
			b:    [2]string{"", exampleSeriesEName},
			same: false,
		},
	}
	for _, tc := range cases {
		t.Run(tc.name, func(t *testing.T) {
			require.Equal(t, tc.same,
				watchorder.WatchOrderLookupKey(tc.a[0], tc.a[1]) == watchorder.WatchOrderLookupKey(tc.b[0], tc.b[1]))
		})
	}
}

func TestGetWatchOrderHourlyThrottle(t *testing.T) {
	type storedRecord struct {
		id      string
		age     time.Duration // last_checked_at
		corrupt bool          // another show's rows under this item
	}
	type testCase struct {
		name          string
		record        *storedRecord
		stampAge      *time.Duration // nil: no stamp; negative: stamp in the future
		force         bool
		title         string
		watchlistID   string
		fail          bool
		wantSearches  int
		wantRelations int
		wantItems     int
		wantLookup    bool
		wantErr       bool
		wantReadingID uint64
		wantRepaired  bool
	}

	fiveHours := 5 * time.Hour
	hours := func(n int) *time.Duration {
		age := time.Duration(n) * time.Hour
		return &age
	}
	minutes := func(n int) *time.Duration {
		age := time.Duration(n) * time.Minute
		return &age
	}

	cases := []testCase{
		{
			name:      "stored record is served on an unforced open",
			record:    &storedRecord{id: exampleSeriesEID, age: fiveHours},
			wantItems: 3,
		},
		{
			name:      "forced open inside the day reuses the record",
			record:    &storedRecord{id: exampleSeriesEID, age: fiveHours},
			stampAge:  hours(20),
			force:     true,
			wantItems: 3,
		},
		{
			name:      "a stamp just under the day still throttles",
			record:    &storedRecord{id: exampleSeriesEID, age: fiveHours},
			stampAge:  hours(23),
			force:     true,
			wantItems: 3,
		},
		{
			name:          "the day expires and one relation walk runs",
			record:        &storedRecord{id: exampleSeriesEID, age: fiveHours},
			stampAge:      hours(24 + 1),
			force:         true,
			wantItems:     3,
			wantLookup:    true,
			wantRelations: 1,
			wantReadingID: exampleSeriesEReading.id,
		},
		{
			name:      "a stamp in the future keeps throttling after a clock change",
			record:    &storedRecord{id: exampleSeriesEID, age: fiveHours},
			stampAge:  minutes(-10),
			force:     true,
			wantItems: 3,
		},
		{
			name:     "a title with no record fails fast inside the day",
			stampAge: hours(10),
			force:    true,
			wantErr:  true,
		},
		{
			name:          "a title with no record is searched again after the day",
			stampAge:      hours(24 + 1),
			force:         true,
			wantSearches:  1,
			wantRelations: 1,
			wantItems:     3,
			wantLookup:    true,
			wantReadingID: exampleSeriesEReading.id,
		},
		{
			name:        "another show's record is not served inside the day",
			record:      &storedRecord{id: exampleSeriesEID, age: fiveHours, corrupt: true},
			stampAge:    minutes(10),
			force:       true,
			title:       exampleSeriesJName,
			watchlistID: exampleSeriesJID,
			wantLookup:  false,
			wantErr:     true,
		},
		{
			name:          "another show's record is repaired after the day",
			record:        &storedRecord{id: exampleSeriesEID, age: fiveHours, corrupt: true},
			stampAge:      hours(24 + 1),
			force:         true,
			title:         exampleSeriesJName,
			watchlistID:   exampleSeriesJID,
			wantSearches:  1,
			wantRelations: 1,
			wantItems:     3,
			wantLookup:    true,
			wantRepaired:  true,
		},
		{
			name:      "a failed refresh keeps the record and does not stamp",
			record:    &storedRecord{id: exampleSeriesEID, age: fiveHours},
			stampAge:  hours(24 + 1),
			force:     true,
			fail:      true,
			wantItems: 3,
		},
	}

	for _, tc := range cases {
		t.Run(tc.name, func(t *testing.T) {
			setupEventStoreTest(t)
			if tc.fail {
				previousRetryDelay := watchorder.AnilistRetryBaseDelay
				watchorder.AnilistRetryBaseDelay = time.Millisecond
				t.Cleanup(func() { watchorder.AnilistRetryBaseDelay = previousRetryDelay })
			}

			title := tc.title
			if title == "" {
				title = exampleSeriesEName
			}
			watchlistID := tc.watchlistID
			if watchlistID == "" {
				watchlistID = exampleSeriesEID
			}

			var stored *watchorder.WatchOrderRecord
			if tc.record != nil {
				checked := time.Now().UTC().Add(-tc.record.age)
				var record watchorder.WatchOrderRecord
				if tc.record.corrupt {
					record = corruptWatchOrder(t, tc.record.id, watchlistID, title, checked)
				} else {
					record = syntheticWatchOrderChecked(t, tc.record.id, checked)
				}
				stored = &record
			}

			lookupKey := watchorder.WatchOrderLookupKey(watchlistID, title)
			if tc.stampAge != nil {
				core.RecordAnimeWatchOrderChecked(lookupKey, time.Now().UTC().Add(-*tc.stampAge))
			}
			stampBefore, hadStamp := core.GetAnimeWatchOrderChecked(lookupKey)

			client, stub := newRealAniListStub(t)
			stub.mu.Lock()
			stub.failing = tc.fail
			stub.mu.Unlock()
			server := newWatchOrderTestServer(t, client)

			record, err := fetchTestWatchOrder(t, server, title, watchlistID, tc.force)
			requireTitleOutcome(t, tc.wantErr, err)

			// A failing AniList is retried, so its attempt count is the retry
			// budget rather than the throttle's business.
			if !tc.fail {
				require.Equal(t, tc.wantSearches, stub.searchCount(), "AniList searches")
				require.Equal(t, tc.wantRelations, stub.totalRelationCount(), "AniList relation walks")
			}
			if tc.wantErr {
				require.Empty(t, record.Items, "a throttled miss must not carry rows")
			} else {
				require.Len(t, record.Items, tc.wantItems, "rows returned")
			}

			stampAfter, hasStamp := core.GetAnimeWatchOrderChecked(lookupKey)
			if tc.wantLookup {
				require.True(t, hasStamp, "a finished walk must record its stamp")
				require.Less(t, time.Since(stampAfter), 5*time.Minute, "stamp must be fresh")
				require.NotNil(t, record.LastCheckedAt)
				require.Less(t, time.Since(*record.LastCheckedAt), 5*time.Minute,
					"a finished walk must timestamp the record")
			} else {
				require.Equal(t, hadStamp, hasStamp, "a throttled answer must not touch the stamp")
				if hadStamp {
					require.WithinDuration(t, stampBefore, stampAfter, time.Second,
						"a throttled answer must keep the stamp it was throttled by")
				}
				if stored != nil && !tc.wantErr {
					require.NotNil(t, record.LastCheckedAt)
					require.WithinDuration(t, *stored.LastCheckedAt, *record.LastCheckedAt, time.Second,
						"a throttled answer must not pretend to have refreshed the record")
				}
			}

			if tc.wantReadingID != 0 {
				require.Equal(t, uint64(exampleSeriesERootID), uint64(record.AniListID),
					"the record must keep pointing at the matched show")
				require.Equal(t, watchorder.WatchOrderSectionReading, entrySection(record, tc.wantReadingID),
					"the manga row of the synthetic record must survive as a reading source")
			}
			if tc.wantRepaired {
				require.Equal(t, exampleSeriesJName, record.Title)
				for _, entry := range record.Items {
					require.NotEqual(t, "Example Series E", entry.TitleEnglish)
				}
			}
		})
	}
}

func entrySection(record watchorder.WatchOrderRecord, id uint64) watchorder.WatchOrderSection {
	for _, entry := range record.Items {
		if uint64(entry.ID) == id {
			return entry.Section
		}
	}
	return ""
}

func TestGetWatchOrderThrottlesEachShowSeparately(t *testing.T) {
	setupEventStoreTest(t)
	stale := time.Now().UTC().Add(-5 * time.Hour)
	syntheticWatchOrderChecked(t, exampleSeriesEID, stale)
	syntheticWatchOrderChecked(t, exampleSeriesJID, stale)

	client, stub := newRealAniListStub(t)
	server := newWatchOrderTestServer(t, client)

	for open := 0; open < 2; open++ {
		record, err := fetchTestWatchOrder(t, server, exampleSeriesEName, exampleSeriesEID, true)
		require.NoError(t, err)
		require.Len(t, record.Items, 3)
	}
	record, err := fetchTestWatchOrder(t, server, exampleSeriesJName, exampleSeriesJID, true)
	require.NoError(t, err)
	require.Len(t, record.Items, 3)

	require.Equal(t, 1, stub.relationCount(uint64(exampleSeriesERootID)),
		"the second open of the same show must be throttled")
	require.Equal(t, 1, stub.relationCount(exampleSeriesJRoot.id),
		"a different show has its own budget")
	require.Zero(t, stub.searchCount(), "both stored ids name their own show")
}

func TestGetWatchOrderRenameBypassesTheThrottle(t *testing.T) {
	setupEventStoreTest(t)
	stale := time.Now().UTC().Add(-5 * time.Hour)
	syntheticWatchOrderChecked(t, exampleSeriesEID, stale)

	oldKey := watchorder.WatchOrderLookupKey(exampleSeriesEID, exampleSeriesEName)
	core.RecordAnimeWatchOrderChecked(oldKey, time.Now().UTC().Add(-10*time.Minute))
	oldStampBefore, _ := core.GetAnimeWatchOrderChecked(oldKey)

	client, stub := newRealAniListStub(t)
	server := newWatchOrderTestServer(t, client)

	renamed := "Example Series E (TV Series 1999)"
	record, err := fetchTestWatchOrder(t, server, renamed, exampleSeriesEID, true)
	require.NoError(t, err)
	require.Equal(t, uint64(exampleSeriesERootID), uint64(record.AniListID))
	require.Equal(t, 1, stub.relationCount(uint64(exampleSeriesERootID)),
		"the renamed item is a new lookup key, so it may refresh once")
	require.Zero(t, stub.searchCount(), "the stored id already names the show")

	oldStampAfter, _ := core.GetAnimeWatchOrderChecked(oldKey)
	require.WithinDuration(t, oldStampBefore, oldStampAfter, time.Second,
		"the old title's stamp must not be rewritten by the new lookup")
	newStamp, seen := core.GetAnimeWatchOrderChecked(watchorder.WatchOrderLookupKey(exampleSeriesEID, renamed))
	require.True(t, seen)
	require.Less(t, time.Since(newStamp), 5*time.Minute)
}

// A title can resolve through an AniList synonym the timeline does not carry:
// "Heavenly Delusion" is only "Tengoku Daimakyo" there. The daemon accepts the
// synonym, so the returned record's own titles need not match the query and the
// GUI must never second-guess it.
func TestGetWatchOrderAcceptsSynonymResolvedTitle(t *testing.T) {
	setupEventStoreTest(t)
	resolved := stubShow{id: 155783, romaji: "Tengoku Daimakyo"}
	server := stubAniListServer(t, func(op string, _ uint64, _ string) (int, string) {
		switch op {
		case "SearchAnime":
			return 0, `{"data":{"Page":{"media":[{"id":155783,"idMal":53393,` +
				`"siteUrl":"https://anilist.co/anime/155783",` +
				`"title":{"romaji":"Tengoku Daimakyo","english":""},` +
				`"synonyms":["Heavenly Delusion"]}]}}}`
		case "MediaRelations":
			return 0, relationsResponseJSON(resolved, "TV",
				edgeJSON("SIDE_STORY", stubShow{id: 155784, romaji: "Tengoku Daimakyo Special"}, "SPECIAL"))
		}
		return 0, "{}"
	})
	client := watchorder.NewAniListClient(server.URL, server.Client())
	server2 := newWatchOrderTestServer(t, client)

	record, err := fetchTestWatchOrder(t, server2, "Heavenly Delusion", "", false)
	require.NoError(t, err)
	require.Equal(t, uint64(155783), uint64(record.AniListID))
	require.NotEmpty(t, record.Items, "the synonym-resolved record must be served")
	require.Equal(t, "Heavenly Delusion", record.Title,
		"the record keeps the watchlist item's title")
}

func TestGetWatchOrderConcurrentOpensShareOneLookup(t *testing.T) {
	setupEventStoreTest(t)

	// No stored record: every request would search AniList without the per-show
	// lock, because all of them read the same absent stamp first.
	client, stub := newRealAniListStub(t)
	server := newWatchOrderTestServer(t, client)

	const opens = 6
	var waitGroup sync.WaitGroup
	records := make([]watchorder.WatchOrderRecord, opens)
	failures := make([]error, opens)
	for index := 0; index < opens; index++ {
		waitGroup.Add(1)
		go func(index int) {
			defer waitGroup.Done()
			records[index], failures[index] = fetchTestWatchOrder(t, server, exampleSeriesEName, exampleSeriesEID, true)
		}(index)
	}
	waitGroup.Wait()

	for index := 0; index < opens; index++ {
		require.NoError(t, failures[index])
		require.Len(t, records[index].Items, 3, "every open must get the record")
		require.Equal(t, uint64(exampleSeriesERootID), uint64(records[index].AniListID))
	}
	require.Equal(t, 1, stub.searchCount(),
		"opening the same show %d times at once must search AniList once", opens)
	require.Equal(t, 1, stub.relationCount(uint64(exampleSeriesERootID)))
}

func TestGetWatchOrderRetriesAfterATransientFailure(t *testing.T) {
	setupEventStoreTest(t)
	previousRetryDelay := watchorder.AnilistRetryBaseDelay
	watchorder.AnilistRetryBaseDelay = time.Millisecond
	t.Cleanup(func() { watchorder.AnilistRetryBaseDelay = previousRetryDelay })

	client, stub := newRealAniListStub(t)
	stub.failing = true
	server := newWatchOrderTestServer(t, client)

	_, err := fetchTestWatchOrder(t, server, exampleSeriesEName, exampleSeriesEID, true)
	require.Error(t, err, "an AniList outage is not a missing title")
	require.NotErrorIs(t, err, core.ErrAniListTitleMissing,
		"an outage must not be recorded as 'AniList has no such anime'")
	_, seen := core.GetAnimeWatchOrderChecked(watchorder.WatchOrderLookupKey(exampleSeriesEID, exampleSeriesEName))
	require.False(t, seen, "a transient failure must not spend the daily budget")

	stub.mu.Lock()
	stub.failing = false
	stub.mu.Unlock()

	record, err := fetchTestWatchOrder(t, server, exampleSeriesEName, exampleSeriesEID, true)
	require.NoError(t, err)
	require.Len(t, record.Items, 3, "the retry must be allowed to resolve the show")
	require.Equal(t, 1, stub.relationCount(uint64(exampleSeriesERootID)))
}

func TestGetWatchOrderIgnoresAnUnreadableStampCache(t *testing.T) {
	setupEventStoreTest(t)
	require.NoError(t, os.WriteFile(core.GetAnimeWatchOrderChecksCachePath(),
		[]byte("{not json"), 0o644))

	client, stub := newRealAniListStub(t)
	server := newWatchOrderTestServer(t, client)

	record, err := fetchTestWatchOrder(t, server, exampleSeriesEName, exampleSeriesEID, true)
	require.NoError(t, err, "a corrupt throttle file must not block every lookup")
	require.Len(t, record.Items, 3)
	require.Equal(t, 1, stub.relationCount(uint64(exampleSeriesERootID)))
}
