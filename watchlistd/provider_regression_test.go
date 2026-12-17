package watchlist

import (
	"context"
	"encoding/json/v2"
	"io"
	"net/http"
	"net/http/httptest"
	"os"
	"path/filepath"
	"testing"
	"time"

	"github.com/actions-bot-builder/dotfiles/watchlistd/anilist"
	"github.com/stretchr/testify/require"
)

// Provider fixtures keep external response parsing realistic; watchlist state
// in the tests is synthetic.

// fixtureTestingT is what the fixture readers need from *testing.T and
// *testing.F, so fuzz seeds can load the same provider responses.
type fixtureTestingT interface {
	require.TestingT
	Helper()
}

func providerFixture(t fixtureTestingT, name string) []byte {
	t.Helper()
	data, err := os.ReadFile(filepath.Join("testdata", "provider", name))
	require.NoErrorf(t, err, "read fixture %s", name)
	return data
}

func realAniListServer(t *testing.T, byID map[int]string) *httptest.Server {
	t.Helper()
	bodies := make(map[int][]byte, len(byID))
	for id, name := range byID {
		bodies[id] = providerFixture(t, name)
	}
	return httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		body, _ := io.ReadAll(r.Body)
		var request struct {
			Variables struct {
				ID int `json:"id"`
			} `json:"variables"`
		}
		_ = json.Unmarshal(body, &request)
		fixture, ok := bodies[request.Variables.ID]
		if !ok {
			w.WriteHeader(http.StatusNotFound)
			return
		}
		w.Header().Set("Content-Type", "application/json")
		_, _ = w.Write(fixture)
	}))
}

func syntheticTVItem(id, title string, progress, totalUnits uint32) MediaItem {
	return MediaItem{
		ID: id, Type: MediaTypeTV, Title: title,
		Progress: new(progress), TotalUnits: new(totalUnits),
		UnitName: new("Season"),
	}
}

func syntheticProviderSeasonEntry(id uint64, title, startDate string) WatchOrderStoredEntry {
	return WatchOrderStoredEntry{
		ID: FlexUint64(id), TitleEnglish: title, TitleRomaji: title,
		Format: anilist.MediaFormatTv, Status: anilist.MediaStatusFinished,
		StartDate: startDate, Section: WatchOrderSectionMain,
	}
}

func syntheticReleaseRecord(watchlistID, title string, aniListID FlexUint64,
	upcoming WatchOrderStoredEntry) WatchOrderRecord {
	upcoming.Section = WatchOrderSectionMain
	items := []WatchOrderStoredEntry{
		syntheticProviderSeasonEntry(uint64(aniListID)+1, title+" Season 1", "2020-01-01"),
		syntheticProviderSeasonEntry(uint64(aniListID)+2, title+" Season 2", "2021-01-01"),
		syntheticProviderSeasonEntry(uint64(aniListID)+3, title+" Season 3", "2022-01-01"),
		upcoming,
	}
	return WatchOrderRecord{
		AniListID: aniListID, WatchlistID: watchlistID, Title: title, Items: items,
	}
}

func syntheticAiredSequelRecord(watchlistID, title string, includeSequel bool) WatchOrderRecord {
	items := []WatchOrderStoredEntry{syntheticProviderSeasonEntry(126192, title, "2021-07-03")}
	if includeSequel {
		items = append(items, syntheticProviderSeasonEntry(154692, title+" Season 2", "2023-10-07"))
	}
	items = append(items, WatchOrderStoredEntry{
		ID: 116266, TitleEnglish: "Example Source", TitleRomaji: "Example Source",
		Format: anilist.MediaFormatManga, Status: anilist.MediaStatusFinished,
		StartDate: "2020-03-04", Section: WatchOrderSectionReading,
	})
	return WatchOrderRecord{
		AniListID: 126192, WatchlistID: watchlistID, Title: title, Items: items,
	}
}

// An announced entry is numbered for alerts but excluded from the aired total.
func TestProviderAnnouncedSeasonIsUpcomingNotCounted(t *testing.T) {
	record := syntheticReleaseRecord("test:series-e", "Example Caught Up", 21202,
		WatchOrderStoredEntry{ID: 187924, Format: anilist.MediaFormatTv,
			StartDate: "2027-01-01", Status: anilist.MediaStatusNotYetReleased})
	seasons := BuildWatchOrderSeasons(record)
	require.Equal(t, 3, seasons.Count,
		"only the three aired seasons are available")
	require.Equal(t, 4, seasons.NumberByEntry[187924],
		"the announced season keeps its season number for the release alert")

	item := syntheticTVItem("test:series-e", "Example Caught Up", 3, 4)
	require.True(t, applyFranchiseSeasonCount(&item, seasons))
	require.Equal(t, uint32(3), *item.TotalUnits,
		"an announced season must not stay in the available count")
	require.True(t, armUpcomingRelease(&item, record, "2026-11-12"))
	require.NotNil(t, item.NextReleaseDate)
	require.Equal(t, "2027-01-01", *item.NextReleaseDate)
	require.NotNil(t, item.NextReleaseUnit)
	require.Equal(t, uint32(4), *item.NextReleaseUnit)
	require.Equal(t, "Upcoming", *item.Status)
	require.Equal(t, *item.TotalUnits, *item.Progress,
		"the viewer is caught up with the aired seasons")
}

// Ignoring a badly done watch order row is an override: the row must not count
// as an available season or arm a release after the user excluded it.
func TestIgnoredWatchOrderRowIsNotCountedOrArmed(t *testing.T) {
	record := syntheticReleaseRecord("test:series-e", "Example Caught Up", 21202,
		WatchOrderStoredEntry{ID: 187924, Format: anilist.MediaFormatTv,
			StartDate: "2027-01-01", Status: anilist.MediaStatusNotYetReleased})
	record.Overrides = map[string]map[watchOrderOverrideField]string{
		"187924": {watchOrderOverrideFieldIgnored: "true"},
	}
	seasons := BuildWatchOrderSeasons(record)
	require.Equal(t, 3, seasons.Count)
	require.NotContains(t, seasons.NumberByEntry, uint64(187924))

	item := syntheticTVItem("test:series-e", "Example Caught Up", 3, 3)
	require.False(t, armUpcomingRelease(&item, record, "2026-11-12"),
		"the ignored announced season must not arm a release")
	require.Nil(t, item.NextReleaseDate)
	require.Nil(t, item.NextReleaseUnit)
}

func TestTVMazePreviewIgnoresTheEmptyFutureSeason(t *testing.T) {
	useTestStorage(t, t.TempDir())
	stubTVMazeOK(t, string(providerFixture(t, "tvmaze_preview_example.json")))

	preview, found, err := tvmazePreview(context.Background(), "tt9999001")
	require.NoError(t, err)
	require.True(t, found)
	require.NotNil(t, preview.TotalUnits)
	require.Equal(t, uint32(3), *preview.TotalUnits,
		"TVMaze's season 4 has no premiere date and no episodes, so it is not available")
}

func realRecordItem(t *testing.T, record WatchOrderRecord, id uint64) WatchOrderStoredEntry {
	t.Helper()
	for _, entry := range record.Items {
		if uint64(entry.ID) == id {
			return entry
		}
	}
	require.FailNowf(t, "missing provider entry", "record %q has no AniList id %d", record.Title, id)
	return WatchOrderStoredEntry{}
}

// The provider answers exercise the relation walk while the stored item and
// watch-order record remain synthetic.
func TestAiredProviderSequelIsDetectedAndAlertable(t *testing.T) {
	store := setupEventStoreTest(t)
	baseDir := store.rootDir

	item := syntheticTVItem("test:series-a", "Example Series D", 1, 1)
	// The synthetic state has only season 1 marked when the provider adds a sequel.
	one := uint32(1)
	item.Progress = &one
	item.TotalUnits = &one
	item.CompletedAt = nil
	// The mark predates the sequel, so it remains eligible for a NEW SEASON alert.
	markedAt := time.Date(2023, 1, 1, 0, 0, 0, 0, time.UTC)
	item.ProgressUpdatedAt = &markedAt
	item.NextReleaseDate = nil
	item.NextReleaseUnit = nil
	item.PremiereStartedSeason = nil
	item.PremiereStartedDate = nil
	item.TrackNextSeason = nil
	item.Status = statusPtr(mediaStatusRunning)
	SaveItem(item)

	firstSeason := syntheticAiredSequelRecord("test:series-a", "Example Series D", false).Items[0]
	require.NoError(t, SaveWatchOrderRecord(baseDir, WatchOrderRecord{
		AniListID:   126192,
		WatchlistID: "test:series-a",
		Title:       "Example Series D",
		Items:       []WatchOrderStoredEntry{firstSeason},
	}))

	server := realAniListServer(t, map[int]string{
		126192: "anilist_series_d.json",
		154692: "anilist_series_d_season_2.json",
	})
	t.Cleanup(server.Close)
	client := NewAniListClient(server.URL, server.Client())

	fresh := GetItem("test:series-a")
	require.NotNil(t, fresh)
	updated, hasNewMain, err := CheckAnimeWatchOrder(context.Background(), baseDir, client, fresh, true)
	require.NoError(t, err)
	require.True(t, updated)
	require.True(t, hasNewMain, "the provider sequel must be detected as a new mainline season")

	refreshed := GetItem("test:series-a")
	require.NotNil(t, refreshed)
	require.NotNil(t, refreshed.TotalUnits)
	require.Equal(t, uint32(2), *refreshed.TotalUnits)
	require.NotNil(t, refreshed.PremiereStartedSeason)
	require.Equal(t, uint32(2), *refreshed.PremiereStartedSeason)
	require.NotNil(t, refreshed.PremiereStartedDate)
	require.Equal(t, "2023-10-07", *refreshed.PremiereStartedDate)
	require.True(t, wantsNextSeason(refreshed),
		"a detected real season must stay tracked so the client keeps alerting")
	require.Nil(t, refreshed.NextReleaseDate, "a season that already aired is a started premiere")

	require.Greater(t, *refreshed.PremiereStartedSeason, *refreshed.Progress)

	// A season that already premiered is not an upcoming release.
	require.Nil(t, refreshed.NextReleaseUnit)

	orders, err := LoadWatchOrders(baseDir)
	require.NoError(t, err)
	record, _, found := FindWatchOrderRecord(orders, "test:series-a", 0, "Example Series")
	require.True(t, found)
	main, reading := 0, 0
	for _, entry := range record.Items {
		switch entry.Section {
		case WatchOrderSectionMain:
			main++
		case WatchOrderSectionReading:
			reading++
		}
	}
	require.Equal(t, 2, main, "the franchise has two mainline seasons")
	require.Equal(t, 1, reading, "the manga source is a reading entry, not a third season")
}

// An announced sequel with no format or start date is still a valid TBA alert.
func TestUndatedProviderSequelIsArmed(t *testing.T) {
	record := syntheticReleaseRecord("test:series-b", "Another Example", 113415,
		WatchOrderStoredEntry{ID: 209895, Status: anilist.MediaStatusNotYetReleased})
	item := syntheticTVItem("test:series-b", "Another Example", 3, 3)
	require.NotNil(t, item.Progress)
	require.NotNil(t, item.TotalUnits)
	require.Equal(t, uint32(3), *item.Progress)
	require.Equal(t, uint32(3), *item.TotalUnits)

	upcoming := realRecordItem(t, record, 209895)
	require.Equal(t, WatchOrderSectionMain, upcoming.Section)
	require.Empty(t, upcoming.Format, "AniList leaves an unreleased sequel's format null")
	require.Empty(t, upcoming.StartDate, "this sequel is still TBA")
	require.Equal(t, anilist.MediaStatusNotYetReleased, upcoming.Status)

	today := time.Now().UTC().Format(time.DateOnly)
	require.True(t, armUpcomingRelease(&item, record, today),
		"the TBA sequel must arm an upcoming release")
	require.NotNil(t, item.NextReleaseDate)
	require.Equal(t, "TBA", *item.NextReleaseDate)
	require.NotNil(t, item.NextReleaseUnit)
	require.Equal(t, uint32(4), *item.NextReleaseUnit)
	require.True(t, wantsNextSeason(&item))
	require.NotNil(t, item.Status)
	require.Equal(t, "Upcoming", *item.Status)

	require.Equal(t, *item.TotalUnits, *item.Progress)
	require.Equal(t, *item.Progress+1, *item.NextReleaseUnit)
	require.False(t, armUpcomingRelease(&item, record, today), "arming is idempotent")
}

// A completed show with a provider-dated next season must still arm its alert.
func TestProviderFutureSeasonArmsTheAlert(t *testing.T) {
	record := syntheticReleaseRecord("test:series-c", "Example Completed", 108465,
		WatchOrderStoredEntry{ID: 217434, Format: anilist.MediaFormatTv,
			StartDate: "2027-01-01", Status: anilist.MediaStatusNotYetReleased})
	item := syntheticTVItem("test:series-c", "Example Completed", 3, 3)
	item.Status = statusPtr(mediaStatusEnded)
	item.CompletedAt = new(time.Date(2026, 1, 1, 0, 0, 0, 0, time.UTC))
	require.True(t, item.IsCompleted(), "the synthetic item is marked completed")
	require.Equal(t, uint32(3), *item.Progress)
	require.Equal(t, uint32(3), *item.TotalUnits)

	upcoming := realRecordItem(t, record, 217434)
	require.Equal(t, WatchOrderSectionMain, upcoming.Section)
	require.Equal(t, anilist.MediaFormatTv, upcoming.Format)
	require.Equal(t, "2027-01-01", upcoming.StartDate)
	require.Equal(t, anilist.MediaStatusNotYetReleased, upcoming.Status)

	require.True(t, armUpcomingRelease(&item, record, "2026-11-11"))
	require.NotNil(t, item.NextReleaseDate)
	require.Equal(t, "2027-01-01", *item.NextReleaseDate)
	require.NotNil(t, item.NextReleaseUnit)
	require.Equal(t, uint32(4), *item.NextReleaseUnit)
	require.True(t, wantsNextSeason(&item))
	require.Equal(t, "Upcoming", *item.Status)

	// The announced date is not an aired season yet; only the record's own
	// RELEASING status may resolve it into a started premiere.
	require.False(t, applyTrackedSeasonPremiere(&item, record, "2027-01-02"))
	require.Nil(t, item.PremiereStartedSeason)
}

// A stored record that already contains the sequel must not re-report it as
// new on every refresh.
func TestFullProviderRecordDoesNotRealertKnownSequel(t *testing.T) {
	store := setupEventStoreTest(t)
	baseDir := store.rootDir

	item := syntheticTVItem("test:series-a", "Example Series D", 1, 2)
	SaveItem(item)

	full := syntheticAiredSequelRecord("test:series-a", "Example Series D", true)
	require.NoError(t, SaveWatchOrderRecord(baseDir, full))

	server := realAniListServer(t, map[int]string{
		126192: "anilist_series_d.json",
		154692: "anilist_series_d_season_2.json",
	})
	t.Cleanup(server.Close)
	client := NewAniListClient(server.URL, server.Client())

	fresh := GetItem("test:series-a")
	require.NotNil(t, fresh)
	updated, hasNewMain, err := CheckAnimeWatchOrder(context.Background(), baseDir, client, fresh, true)
	require.NoError(t, err)
	require.True(t, updated)
	require.False(t, hasNewMain, "the sequel is already in the stored record")

	refreshed := GetItem("test:series-a")
	require.NotNil(t, refreshed)
	require.Nil(t, refreshed.NextReleaseDate)
	require.Nil(t, refreshed.NextReleaseUnit)
	require.Nil(t, refreshed.PremiereStartedSeason)

	orders, err := LoadWatchOrders(baseDir)
	require.NoError(t, err)
	record, _, found := FindWatchOrderRecord(orders, "test:series-a", 0, "Example Series D")
	require.True(t, found)
	for _, entry := range record.Items {
		require.Falsef(t, entry.IsNew, "known entry %d must not stay new", uint64(entry.ID))
	}
}

// The provider payload has two seasons; the item's stale count must be corrected
// and must not leave an alert armed for a season that does not exist.
func TestTVMazeCorrectsPhantomThirdSeason(t *testing.T) {
	store := setupEventStoreTest(t)
	baseDir := store.rootDir

	item := syntheticTVItem("test:series-d", "Example TV Series", 2, 2)
	item.TvmazeID = new(uint64(54901))
	animeGenre := []string{"Anime"}
	item.Genres = &animeGenre
	three := uint32(3)
	item.TotalUnits = &three // the stale sidecar value the user saw
	SaveItem(item)

	stubTVMazeOK(t, string(providerFixture(t, "tvmaze_aired_example.json")))
	before := cloneMediaItem(item)
	require.True(t, RefreshShowTVMaze(context.Background(), &item))

	require.NotNil(t, item.TotalUnits)
	require.Equal(t, uint32(2), *item.TotalUnits,
		"TVMaze's real two-season list must replace the stale third season")
	require.Nil(t, item.NextReleaseDate)
	require.Nil(t, item.NextReleaseUnit)
	require.Nil(t, item.PremiereStartedSeason,
		"a two-season finished show has no new season to alert on")
	require.NotNil(t, item.LastAirDate)
	require.Equal(t, "2023-12-22", *item.LastAirDate)

	require.True(t, updateItemTVMazeMetadata(before, item))
	persisted := GetItem(item.ID)
	require.NotNil(t, persisted)
	require.NotNil(t, persisted.TotalUnits)
	require.Equal(t, uint32(2), *persisted.TotalUnits)
	require.Nil(t, persisted.NextReleaseDate)
	require.Nil(t, persisted.PremiereStartedSeason)
	metadata, err := readDerivedMetadata(baseDir)
	require.NoError(t, err)
	require.NotNil(t, metadata[item.ID].LatestSeason)
	require.Equal(t, uint32(2), *metadata[item.ID].LatestSeason,
		"the sidecar must not keep re-arming the phantom third season after a restart")
}

// A provider payload with a dated upcoming season gives a caught-up viewer
// next-release fields for the Premiere / Returning Soon alert. The future
// season must not be counted as already aired.
func TestTVMazeUpcomingSeasonArmsTheAlert(t *testing.T) {
	store := setupEventStoreTest(t)
	baseDir := store.rootDir

	item := MediaItem{
		ID:         "tt_example_series_t",
		Type:       MediaTypeTV,
		Title:      "Example Series T",
		TvmazeID:   ptr(uint64(900038052)),
		Progress:   ptr(uint32(3)),
		TotalUnits: ptr(uint32(3)),
		Status:     statusPtr(mediaStatusRunning),
		Genres:     &[]string{"Drama", "Science-Fiction", "Mystery"},
	}
	SaveItem(item)

	stubTVMazeOK(t, string(providerFixture(t, "tvmaze_upcoming_example.json")))
	before := cloneMediaItem(item)
	require.True(t, RefreshShowTVMaze(context.Background(), &item))

	require.NotNil(t, item.TotalUnits)
	require.Equal(t, uint32(3), *item.TotalUnits,
		"a future season is not part of the aired total yet")
	require.NotNil(t, item.NextReleaseUnit)
	require.Equal(t, uint32(4), *item.NextReleaseUnit)
	require.NotNil(t, item.NextReleaseDate)
	require.Equal(t, "2027-07-09", *item.NextReleaseDate)
	require.Nil(t, item.PremiereStartedSeason)

	require.Equal(t, *item.TotalUnits, *item.Progress)
	require.Equal(t, *item.Progress+1, *item.NextReleaseUnit)

	require.True(t, updateItemTVMazeMetadata(before, item))
	persisted := GetItem(item.ID)
	require.NotNil(t, persisted)
	require.NotNil(t, persisted.NextReleaseUnit)
	require.Equal(t, uint32(4), *persisted.NextReleaseUnit)
	require.NotNil(t, persisted.NextReleaseDate)
	require.Equal(t, "2027-07-09", *persisted.NextReleaseDate)
	metadata, err := readDerivedMetadata(baseDir)
	require.NoError(t, err)
	require.NotNil(t, metadata[item.ID].NextAirSeason)
	require.Equal(t, uint32(4), *metadata[item.ID].NextAirSeason)
	require.NotNil(t, metadata[item.ID].NextAirDate)
	require.Equal(t, "2027-07-09", *metadata[item.ID].NextAirDate)
}
