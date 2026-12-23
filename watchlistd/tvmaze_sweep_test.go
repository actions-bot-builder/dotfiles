package watchlist

import (
	"context"
	"net/http"
	"os"
	"path/filepath"
	"strings"
	"sync"
	"sync/atomic"
	"testing"
	"time"

	"github.com/actions-bot-builder/dotfiles/watchlistd/anilist"
	"github.com/samber/lo"
	"github.com/stretchr/testify/require"
)

func TestCheckAllShowsOrdersCandidatesByLeastRecentlyChecked(t *testing.T) {
	newTestStorage(t)

	now := time.Now().UTC()
	SaveItem(MediaItem{Type: MediaTypeTV, ID: "tt1000011"})
	SaveItem(MediaItem{Type: MediaTypeTV, ID: "tt1000009"})
	SaveItem(MediaItem{Type: MediaTypeTV, ID: "tt1000010"})
	RecordItemChecked("tt1000011", now.Add(-3*24*time.Hour))
	RecordItemChecked("tt1000010", now.Add(-20*24*time.Hour))
	RecordItemChecked("tt1000009", now.Add(-30*24*time.Hour))

	var checkedOrder []string
	stubHTTPClient(t, func(req *http.Request) *http.Response {
		checkedOrder = append(checkedOrder, req.URL.Query().Get("imdb"))
		return jsonResponse(http.StatusNotFound, `{}`)
	})

	CheckAllShows(context.Background(), t.TempDir(), TriggerUpdatesPayload{Force: ptr(true)})

	for _, id := range []string{"tt1000009", "tt1000010", "tt1000011"} {
		_, ok := GetItemLastChecked(id)
		require.True(t, ok, "local check time should be recorded for %s", id)
	}
	require.Equal(t, []string{"tt1000009", "tt1000010", "tt1000011"}, checkedOrder)
}

// A second scan answers with nothing updated while the first is still running.
func TestCheckAllShowsSkipsADuplicateScan(t *testing.T) {
	newTestStorage(t)
	SaveItem(MediaItem{Type: MediaTypeTV, ID: "tt1000014", Title: "Scanned Show"})

	entered := make(chan struct{})
	release := make(chan struct{})
	var lookups atomic.Int32
	stubHTTPClient(t, func(request *http.Request) *http.Response {
		if strings.Contains(request.URL.Path, "/lookup/shows") && lookups.Add(1) == 1 {
			close(entered)
			select {
			case <-release:
			case <-time.After(10 * time.Second):
			}
		}
		return jsonResponse(http.StatusOK, `{"id": 1, "status": "Ended"}`)
	})

	firstDone := make(chan int, 1)
	go func() {
		updated, _ := CheckAllShowsReport(context.Background(), t.TempDir(), TriggerUpdatesPayload{Force: ptr(true)})
		firstDone <- updated
	}()
	<-entered

	secondDone := make(chan int, 1)
	go func() {
		updated, _ := CheckAllShowsReport(context.Background(), t.TempDir(), TriggerUpdatesPayload{Force: ptr(true)})
		secondDone <- updated
	}()
	select {
	case updated := <-secondDone:
		require.Equal(t, 0, updated, "the duplicate scan must not visit the candidates")
	case <-time.After(2 * time.Second):
		close(release)
		t.Fatal("a duplicate scan must answer without waiting on the running one")
	}

	close(release)
	require.Equal(t, 1, <-firstDone)
	require.EqualValues(t, 1, lookups.Load())
}

func TestCheckAllShowsSkipsShowsDeletedMidScan(t *testing.T) {
	newTestStorage(t)

	first := MediaItem{Type: MediaTypeTV, ID: "tt1000012", Title: "Candidate One", TvmazeID: ptr(uint64(1))}
	second := MediaItem{Type: MediaTypeTV, ID: "tt1000013", Title: "Candidate Two", TvmazeID: ptr(uint64(2))}
	SaveItem(first)
	SaveItem(second)
	now := time.Now().UTC()
	RecordItemChecked(first.ID, now.Add(-10*24*time.Hour))
	RecordItemChecked(second.ID, now.Add(-5*24*time.Hour))

	var requests int
	stubHTTPClient(t, func(*http.Request) *http.Response {
		requests++
		DeleteItem(second.ID)
		return jsonResponse(http.StatusOK, `{"id": 1, "status": "Ended"}`)
	})

	CheckAllShows(context.Background(), t.TempDir(), TriggerUpdatesPayload{Force: ptr(true)})

	require.Equal(t, 1, requests, "a show deleted mid-scan must be skipped before its request")
	require.Nil(t, GetItem(second.ID), "deleted shows must not be resurrected")
	items := LoadItems()
	require.Len(t, items, 1)
	require.Equal(t, first.ID, items[0].ID)
}

func TestCheckAllShowsPreservesConcurrentNotesEdit(t *testing.T) {
	newTestStorage(t)

	SaveItem(MediaItem{
		Type:  MediaTypeTV,
		ID:    "tt1000014",
		Title: "Preserve Notes MediaItem",
		Notes: ptr("Initial Note"),
	})

	var hookOnce sync.Once
	stubHTTPClient(t, func(*http.Request) *http.Response {
		hookOnce.Do(func() {
			_ = UpdateNotes("tt1000014", UpdateNotesPayload{Notes: "User Note Saved Concurrently"})
		})
		return jsonResponse(http.StatusOK, `{
			"id": 888,
			"status": "Running",
			"_embedded": {"seasons": [{"number": 1, "premiereDate": "2026-01-01"}]}
		}`)
	})

	CheckAllShows(context.Background(), t.TempDir(), TriggerUpdatesPayload{Force: ptr(true)})

	showAfter := GetItem("tt1000014")
	require.NotNil(t, showAfter)
	require.NotNil(t, showAfter.Notes)
	require.Equal(t, "User Note Saved Concurrently", *showAfter.Notes)
}

func TestCheckAllShowsUnchangedMetadataDoesNotRewriteSharedState(t *testing.T) {
	newTestStorage(t)
	now := time.Now().UTC()

	withAirdate := MediaItem{
		Type:          MediaTypeTV,
		ID:            "tt1000015",
		Title:         "Static MediaItem",
		TvmazeID:      ptr(uint64(555)),
		Status:        statusPtr(mediaStatusRunning),
		TotalUnits:    ptr(uint32(1)),
		LastAirDate:   ptr("2020-01-01"),
		LastCheckedAt: ptr(now.Add(-6 * 24 * time.Hour)),
	}
	withoutSeasons := MediaItem{
		Type:     MediaTypeTV,
		ID:       "tt1000016",
		Title:    "Unchanged MediaItem",
		TvmazeID: ptr(uint64(777)),
		Status:   statusPtr(mediaStatusRunning),
	}
	SaveItem(withAirdate)
	SaveItem(withoutSeasons)

	store := currentEventStore()
	initialEvents, err := store.Load(context.Background())
	require.NoError(t, err)
	require.NotEmpty(t, initialEvents)

	stubHTTPClient(t, func(req *http.Request) *http.Response {
		switch {
		case strings.Contains(req.URL.String(), "shows/555"):
			return jsonResponse(http.StatusOK, `{
				"id": 555,
				"status": "Running",
				"_embedded": {"seasons": [{"number": 1, "premiereDate": "2020-01-01"}]}
			}`)
		case strings.Contains(req.URL.String(), "shows/777"):
			return jsonResponse(http.StatusOK, `{
				"id": 777,
				"status": "Running",
				"_embedded": {"seasons": []}
			}`)
		default:
			return jsonResponse(http.StatusNotFound, `{}`)
		}
	})

	updated := CheckAllShows(context.Background(), t.TempDir(), TriggerUpdatesPayload{Force: ptr(false)})
	require.Zero(t, updated, "unchanged metadata must not be persisted")

	afterEvents, err := store.Load(context.Background())
	require.NoError(t, err)
	require.Len(t, afterEvents, len(initialEvents), "unchanged metadata must not append events")

	for _, tc := range []struct {
		item            MediaItem
		wantLastChecked *time.Time
	}{
		{item: withAirdate, wantLastChecked: withAirdate.LastCheckedAt},
		{item: withoutSeasons, wantLastChecked: nil},
	} {
		stored := GetItem(tc.item.ID)
		require.NotNil(t, stored)
		require.Equal(t, tc.wantLastChecked, stored.LastCheckedAt, "per-machine check times must not rewrite shared show JSON")
		lastChecked, ok := GetItemLastChecked(tc.item.ID)
		require.True(t, ok, "the local throttle cache should record the completed request for %s", tc.item.ID)
		require.WithinDuration(t, time.Now().UTC(), lastChecked, 2*time.Second)
	}
}

func TestCheckAllShowsDoesNotRecordFailedServerResponse(t *testing.T) {
	newTestStorage(t)
	SaveItem(MediaItem{
		Type:     MediaTypeTV,
		ID:       "tt1000017",
		Title:    "Server Error MediaItem",
		TvmazeID: ptr(uint64(12345)),
		Status:   statusPtr(mediaStatusRunning),
	})
	stubHTTPClient(t, func(*http.Request) *http.Response {
		return jsonResponse(http.StatusServiceUnavailable, `{}`)
	})

	CheckAllShows(context.Background(), t.TempDir(), TriggerUpdatesPayload{Force: ptr(true)})
	_, checked := GetItemLastChecked("tt1000017")
	require.False(t, checked, "5xx responses must remain eligible for retry")
	show := GetItem("tt1000017")
	require.NotNil(t, show)
	require.Equal(t, "Running", *show.Status)
}

func TestCheckAllShowsDoesNotThrottleWhenMetadataSidecarCannotBeSaved(t *testing.T) {
	tmpDir := newTestStorage(t)
	SaveItem(MediaItem{
		Type:     MediaTypeTV,
		ID:       "tt1000018",
		Title:    "Unwritable Update",
		TvmazeID: ptr(uint64(4567)),
		Status:   statusPtr(mediaStatusRunning),
	})
	require.NoError(t, os.Mkdir(filepath.Join(tmpDir, derivedMetadataFilename), 0755))
	stubHTTPClient(t, func(*http.Request) *http.Response {
		return jsonResponse(http.StatusOK, `{
			"id": 4567,
			"status": "Ended",
			"_embedded": {"seasons": []}
		}`)
	})

	updated := CheckAllShows(context.Background(), t.TempDir(), TriggerUpdatesPayload{Force: ptr(true)})

	require.Zero(t, updated, "an update that was not persisted must not count as saved")
	_, checked := GetItemLastChecked("tt1000018")
	require.False(t, checked, "failed persistence must leave the show eligible for retry")
}

func TestCheckAllShowsUsesMachineLocalCheckCache(t *testing.T) {
	t.Setenv("GH_TOKEN", "")
	t.Setenv("GITHUB_TOKEN", "")
	firstMachine := t.TempDir()
	firstConfig := &StorageConfig{
		BaseDir: firstMachine,
	}
	SetStorageConfig(firstConfig)
	sharedCheckedAt := time.Now().UTC()
	show := MediaItem{
		Type:          MediaTypeTV,
		ID:            "tt1000019",
		Title:         "Already Checked MediaItem",
		TvmazeID:      ptr(uint64(123)),
		LastCheckedAt: &sharedCheckedAt,
	}
	SaveItem(show)
	firstChecked := time.Now().UTC()
	RecordItemChecked(show.ID, firstChecked)

	secondMachine := t.TempDir()
	useTestStorage(t, secondMachine)
	SaveItem(show)

	var requests int
	stubHTTPClient(t, func(*http.Request) *http.Response {
		requests++
		return jsonResponse(http.StatusOK, `{
			"id": 123,
			"status": "Running",
			"_embedded": {"seasons": []}
		}`)
	})
	CheckAllShows(context.Background(), t.TempDir(), TriggerUpdatesPayload{})
	require.Equal(t, 1, requests, "another machine should keep an independent throttle cache")
	require.FileExists(t, getChecksCachePath())

	SetStorageConfig(firstConfig)
	firstGot, ok := GetItemLastChecked(show.ID)
	require.True(t, ok)
	require.Equal(t, firstChecked.Format(time.RFC3339), firstGot.Format(time.RFC3339), "the second machine's check must not overwrite this machine's cache")
}

func TestCheckAllShowsRefreshesCalendarEvenWhenCalendarIsFresh(t *testing.T) {
	newTestStorage(t)
	t.Setenv("GH_TOKEN", "")
	t.Setenv("GITHUB_TOKEN", "")
	SaveItem(MediaItem{
		Type:            MediaTypeTV,
		ID:              "tt1000020",
		Title:           "Background Calendar MediaItem",
		TvmazeID:        ptr(uint64(567)),
		Status:          statusPtr(mediaStatusRunning),
		NextReleaseDate: ptr("2026-11-01"),
		NextReleaseUnit: ptr(uint32(2)),
	})
	repoPath := t.TempDir()
	require.NoError(t, SyncCalendar(context.Background(), repoPath, true))
	calendarPath := getICSPath()
	info, err := os.Stat(calendarPath)
	require.NoError(t, err)
	require.NoError(t, os.Chtimes(calendarPath, time.Now(), info.ModTime()))

	stubHTTPClient(t, func(*http.Request) *http.Response {
		return jsonResponse(http.StatusOK, `{
			"id": 567,
			"status": "Running",
			"_embedded": {"seasons": [{"number": 3, "premiereDate": "2027-01-15"}]}
		}`)
	})

	CheckAllShows(context.Background(), repoPath, TriggerUpdatesPayload{Force: ptr(true)})
	refreshedShow := GetItem("tt1000020")
	require.NotNil(t, refreshedShow)
	require.Nil(t, refreshedShow.LastCheckedAt, "per-machine check times should not rewrite shared show JSON")
	_, checked := GetItemLastChecked("tt1000020")
	require.True(t, checked, "the local throttle cache should record the completed request")
	updatedCalendar, err := os.ReadFile(calendarPath)
	require.NoError(t, err)
	require.Contains(t, string(updatedCalendar), "DTSTART;VALUE=DATE:20270115")
	require.NotContains(t, string(updatedCalendar), "DTSTART;VALUE=DATE:20261101")
}

func TestCheckAllShowsRetriesAfterRateLimit(t *testing.T) {
	newTestStorage(t)
	SaveItem(MediaItem{
		Type:     MediaTypeTV,
		ID:       "tt1000022",
		Title:    "Rate Limited MediaItem",
		TvmazeID: ptr(uint64(987)),
		Status:   statusPtr(mediaStatusRunning),
	})

	rateLimitSleepCalls := 0
	previousSleep := tvmazeSleep
	tvmazeSleep = func(context.Context, time.Duration) { rateLimitSleepCalls++ }
	t.Cleanup(func() { tvmazeSleep = previousSleep })

	requestCount := 0
	stubHTTPClient(t, func(*http.Request) *http.Response {
		requestCount++
		if requestCount == 1 {
			return jsonResponse(http.StatusTooManyRequests, `{}`)
		}
		return jsonResponse(http.StatusOK, `{
			"id": 987,
			"status": "Running",
			"_embedded": {"seasons": []}
		}`)
	})

	CheckAllShows(context.Background(), t.TempDir(), TriggerUpdatesPayload{})
	_, checkedAfterLimit := GetItemLastChecked("tt1000022")
	require.False(t, checkedAfterLimit, "a 429 response must not count as a completed check")

	CheckAllShows(context.Background(), t.TempDir(), TriggerUpdatesPayload{})
	_, checkedAfterSuccess := GetItemLastChecked("tt1000022")
	require.True(t, checkedAfterSuccess)
	require.Equal(t, 2, requestCount)
	require.Equal(t, 1, rateLimitSleepCalls)
}

// The batch scan refreshes a copy and then merges provider fields into the
// stored item; the reopen decision must reach the journal, not just the copy.
func TestBatchUpdatePersistsReopenedCompletedShow(t *testing.T) {
	newTestStorage(t)
	markedWatched := time.Date(2026, 6, 20, 12, 0, 0, 0, time.UTC)
	SaveItem(MediaItem{
		ID: "tt9002", Title: "Reopened Show", Type: MediaTypeTV,
		AddedAt: time.Now().UTC(), TvmazeID: ptr(uint64(9002)),
		Progress: ptr(uint32(3)), TotalUnits: ptr(uint32(3)),
		CompletedAt: &markedWatched, LastAirDate: ptr("2026-06-17"),
		Status: statusPtr(mediaStatusRunning), Tags: ptr([]string{"USER TAG"}),
	})
	stubTVMazeOK(t, `{"id":9002,"status":"Running","_embedded":{"previousepisode":{"airdate":"2026-08-15"},"seasons":[{"number":3,"premiereDate":"2026-04-01","endDate":"2026-08-15"}]}}`)

	updated, failures := CheckAllShowsReport(context.Background(), getBaseDir(),
		TriggerUpdatesPayload{Force: ptr(true)})
	require.Empty(t, failures)
	require.Equal(t, 1, updated)

	stored := GetItem("tt9002")
	require.NotNil(t, stored)
	require.Nil(t, stored.CompletedAt, "an episode after the mark reopens the show on disk")
	require.Equal(t, uint32(2), *stored.Progress)
	require.Equal(t, "2026-08-15", *stored.LastAirDate)

	// The reopen must be journaled, not a memory-only change: only a replay can
	// bring it back after a restart, since the derived sidecar never holds progress.
	store, ok := currentEventStore().(*JSONLStore)
	require.True(t, ok)
	store.InvalidateCache()
	replayed := GetItem("tt9002")
	require.NotNil(t, replayed)
	require.Nil(t, replayed.CompletedAt, "the reopen survives a rebuild from the journal")
	require.Equal(t, uint32(2), *replayed.Progress)
}

// A TVMaze pass and an AniList watch-order refresh can overlap: the armed anime's
// release state belongs to AniList, so a merge built from the pre-fetch copy must
// not write those fields back.
func TestBatchUpdateKeepsWatchOrderStateWrittenDuringTheRequest(t *testing.T) {
	newTestStorage(t)
	today := time.Now().UTC()
	airedDate := today.AddDate(0, 0, -10).Format(time.DateOnly)
	armedDate := today.AddDate(0, 0, 30).Format(time.DateOnly)
	armedUnit := uint32(2)
	SaveItem(MediaItem{
		ID: "tt9100", Title: "Armed Anime", Type: MediaTypeTV, AddedAt: today,
		TvmazeID: ptr(uint64(9100)), Tags: ptr([]string{animeTag}),
		TrackNextSeason: ptr(true), Status: statusPtr(mediaStatusAiring),
	})

	details := `{"id":9100,"status":"Running","genres":["Fantasy"],` +
		`"_embedded":{"previousepisode":{"airdate":"` + airedDate + `"},` +
		`"seasons":[{"number":1,"premiereDate":"2020-01-01","endDate":"2020-03-01"},` +
		`{"number":2,"premiereDate":"` + armedDate + `"}]}}`

	// The AniList watch order refresh lands while TVMaze is being queried.
	var armed sync.Once
	stubHTTPClient(t, func(*http.Request) *http.Response {
		armed.Do(func() {
			require.NoError(t, updateItemWatchOrderState("tt9100", func(current *MediaItem) {
				current.NextReleaseDate = &armedDate
				current.NextReleaseUnit = &armedUnit
				current.Status = statusPtr(mediaStatusUpcoming)
			}))
		})
		return jsonResponse(http.StatusOK, details)
	})

	updated, failures := CheckAllShowsReport(context.Background(), getBaseDir(),
		TriggerUpdatesPayload{Force: ptr(true)})
	require.Empty(t, failures)
	require.Equal(t, 1, updated)

	stored := GetItem("tt9100")
	require.NotNil(t, stored)
	require.Equal(t, armedDate, *stored.NextReleaseDate, "the AniList date survives the TVMaze merge")
	require.Equal(t, armedUnit, *stored.NextReleaseUnit)
	require.Equal(t, "Upcoming", *stored.Status, "the AniList status survives the TVMaze merge")
	require.Equal(t, []string{"Fantasy"}, *stored.Genres, "the provider change is still written")
}

func TestReopenAfterNewEpisodesIgnoresMoviesAndUnwatchedShows(t *testing.T) {
	markedWatched := time.Date(2026, 1, 2, 0, 0, 0, 0, time.UTC)

	movie := MediaItem{ID: "tt9100", Type: MediaTypeMovie, CompletedAt: &markedWatched}
	require.False(t, reopenAfterNewEpisodes(&movie, "2026-05-01"))
	require.NotNil(t, movie.CompletedAt)

	// an unwatched show has no completion to undo
	progress := uint32(1)
	total := uint32(3)
	series := MediaItem{ID: "tt9101", Type: MediaTypeTV, Progress: &progress, TotalUnits: &total}
	require.False(t, reopenAfterNewEpisodes(&series, "2026-05-01"))
	require.Equal(t, uint32(1), *series.Progress)

	// same-day airing counts as covered: the mark already includes it
	watched := MediaItem{ID: "tt9102", Type: MediaTypeTV, Progress: &total, TotalUnits: &total,
		CompletedAt: &markedWatched, LastAirDate: ptr("2026-01-01")}
	require.False(t, reopenAfterNewEpisodes(&watched, "2026-01-02"))
	require.NotNil(t, watched.CompletedAt)

	// a first sync after adding the show as already watched must not reopen it:
	// the historical sentinel is not a real mark
	sentinel := time.Date(2000, 1, 1, 0, 0, 0, 0, time.UTC)
	fresh := MediaItem{ID: "tt9103", Type: MediaTypeTV, Progress: &total, TotalUnits: &total,
		CompletedAt: &sentinel}
	require.False(t, reopenAfterNewEpisodes(&fresh, "2026-05-01"))
	require.NotNil(t, fresh.CompletedAt)

	// nothing newly aired since the last sync, even when old episodes are newer
	// than the mark
	stale := MediaItem{ID: "tt9104", Type: MediaTypeTV, Progress: &total, TotalUnits: &total,
		CompletedAt: &markedWatched, LastAirDate: ptr("2026-07-01")}
	require.False(t, reopenAfterNewEpisodes(&stale, "2026-07-01"))
	require.NotNil(t, stale.CompletedAt)
}

// A usable watch order owns the season timeline, and the loader ignores the
// TVMaze sidecar for those fields. A refresh must not rewrite them in memory
// either: the change it reported vanished on the next reload, and the reopen it
// derived from TVMaze's single-season air date cleared a completion the store
// could not explain.
func TestBatchUpdateLeavesWatchOrderOwnedFieldsAlone(t *testing.T) {
	newTestStorage(t)
	baseDir := getBaseDir()
	markedWatched := time.Date(2025, 4, 1, 0, 0, 0, 0, time.UTC)
	require.NoError(t, SaveWatchOrderRecord(baseDir, WatchOrderRecord{
		AniListID: 770, WatchlistID: "tt9300", Title: "Owned Anime",
		Items: []WatchOrderStoredEntry{
			EntryFromNode(WatchOrderNode{ID: 7701, TitleEnglish: "Owned Anime",
				Format: anilist.MediaFormatTv, Status: anilist.MediaStatusFinished, StartDate: "2024-01-01"},
				WatchOrderSectionMain, 0, false, "tt9300"),
			EntryFromNode(WatchOrderNode{ID: 7702, TitleEnglish: "Owned Anime Season 2",
				Format: anilist.MediaFormatTv, Status: anilist.MediaStatusFinished, StartDate: "2025-01-01"},
				WatchOrderSectionMain, 0, false, ""),
		},
	}))
	SaveItem(MediaItem{
		ID: "tt9300", Title: "Owned Anime", Type: MediaTypeTV, AddedAt: time.Now().UTC(),
		TvmazeID: ptr(uint64(9300)), Tags: ptr([]string{animeTag}),
		Progress: ptr(uint32(2)), TotalUnits: ptr(uint32(2)),
		CompletedAt: &markedWatched, Status: statusPtr(mediaStatusEnded), LastAirDate: ptr("2025-03-01"),
	})
	stubTVMazeOK(t, `{"id":9300,"status":"Running","genres":["Fantasy"],
		"_embedded":{"previousepisode":{"airdate":"2025-06-05"},
		"seasons":[{"number":1,"premiereDate":"2024-01-01","endDate":"2024-03-01"},
		{"number":2,"premiereDate":"2025-01-01","endDate":"2025-03-20"}]}}`)

	updated, failures := CheckAllShowsReport(context.Background(), baseDir,
		TriggerUpdatesPayload{Force: ptr(true)})
	require.Empty(t, failures)
	require.Equal(t, 1, updated, "the accepted genre change is still written")

	stored := GetItem("tt9300")
	require.NotNil(t, stored)
	require.Equal(t, "Ended", lo.FromPtr(stored.Status),
		"TVMaze must not write a status the loader ignores for this title")
	require.Equal(t, uint32(2), lo.FromPtr(stored.Progress),
		"a completed watch-order-owned show must not be reopened from TVMaze's air date")
	require.NotNil(t, stored.CompletedAt)
	require.Equal(t, "2025-03-01", lo.FromPtr(stored.LastAirDate))
	require.Equal(t, []string{"Fantasy"}, lo.FromPtr(stored.Genres))

	currentEventStore().(*JSONLStore).InvalidateCache()
	reloaded := GetItem("tt9300")
	require.NotNil(t, reloaded)
	require.Equal(t, "Ended", lo.FromPtr(reloaded.Status), "the journal's status must survive a reload")
	require.Equal(t, uint32(2), lo.FromPtr(reloaded.Progress))
	require.NotNil(t, reloaded.CompletedAt)
	require.Equal(t, "2025-03-01", lo.FromPtr(reloaded.LastAirDate))
	require.Equal(t, []string{"Fantasy"}, lo.FromPtr(reloaded.Genres),
		"a field TVMaze does own must survive the reload too")
}
