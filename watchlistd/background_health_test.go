package watchlist

import (
	"context"
	"errors"
	"fmt"
	"net/http"
	"strings"
	"testing"
	"time"

	"github.com/actions-bot-builder/dotfiles/watchlistd/anilist"
	"github.com/stretchr/testify/require"
)

func TestBackgroundHealthOnlyWarnsForPermanentFailures(t *testing.T) {
	var health backgroundHealth

	require.False(t, health.fail(jobAniList,
		fmt.Errorf("%w: remaining titles resume next pass", ErrAniListRateLimited)))
	require.False(t, health.fail(jobTVMaze, fmt.Errorf("%w: 429", errProviderTransient)))
	require.False(t, health.fail(jobCalendar, context.Canceled))
	require.False(t, health.warning(), "transient failures must not raise the persistent warning")

	require.True(t, health.fail(jobAniList, errors.New("anilist: relations fetch failed")))
	require.True(t, health.warning())
	require.Contains(t, health.summary(), "anilist")

	require.False(t, health.fail(jobAniList, errors.New("anilist: relations fetch failed")),
		"an unchanged failure must not repeat the warning")

	require.True(t, health.succeed(jobAniList))
	require.False(t, health.warning(), "a successful pass must clear the warning")
	require.False(t, health.succeed(jobAniList))
}

func TestDataIntegrityJobsBecomeVisibleOnTheFirstFailure(t *testing.T) {
	var health backgroundHealth
	err := errors.New("marked media folder is unavailable: 23 published items would disappear")

	require.True(t, reportOperationalIssue(context.Background(), &health, jobLocalAvailability,
		"Local media availability export failed", err))
	require.False(t, reportOperationalIssue(context.Background(), &health, jobLocalAvailability,
		"Local media availability export failed", err),
		"an unchanged failure must not resend a desktop notification")

	var availability backgroundHealthStatus
	for _, job := range health.snapshot() {
		if job.Name == jobLocalAvailability {
			availability = job
			break
		}
	}
	require.Equal(t, backgroundStatusFailing, availability.Status)
	require.Equal(t, 2, availability.ConsecutiveFailures)
	require.Contains(t, availability.Message, "23 published items")

	require.True(t, health.succeed(jobLocalAvailability))
	require.False(t, health.warning())

	require.True(t, reportOperationalIssue(context.Background(), &health, jobWatchOrderCounts,
		"Anime watch-order counts need attention", errors.New("unaired season was counted")))
	for _, job := range health.snapshot() {
		if job.Name == jobWatchOrderCounts {
			require.Equal(t, backgroundStatusFailing, job.Status)
			require.Equal(t, 1, job.ConsecutiveFailures)
		}
	}
}

func TestScanFailureIgnoresTransientPassFailures(t *testing.T) {
	transient := scanFailure(jobAniList, []error{
		fmt.Errorf("%w: remaining titles resume next pass", ErrAniListRateLimited),
		fmt.Errorf("%w: 429", errProviderTransient),
	})
	require.True(t, isBenignBackgroundError(transient))

	mixed := scanFailure(jobAniList, []error{
		errors.New("anilist: relations fetch failed"),
		fmt.Errorf("%w: 429", errProviderTransient),
	})
	require.False(t, isBenignBackgroundError(mixed))
	require.Contains(t, mixed.Error(), "relations fetch failed")
}

func TestMissingAniListTitleDoesNotRaiseTheWarning(t *testing.T) {
	var health backgroundHealth
	missing := fmt.Errorf("%w: title %q", errAniListTitleMissing, "Prison School (TV Series 2015–2016) - IMDb")
	require.True(t, isBenignBackgroundError(missing))
	require.False(t, health.fail(jobAniList, scanFailure(jobAniList, []error{missing})))
	require.False(t, health.warning(), "an unmatched title is not the daemon failing")

	erroring := errors.New("anilist relations for id 1: 500")
	require.True(t, health.fail(jobAniList, scanFailure(jobAniList, []error{missing, erroring})))
	require.True(t, health.warning())
	require.Contains(t, health.summary(), "500")
	require.NotContains(t, health.summary(), "anilist: anilist:",
		"the job is named once, by the summary")
}

// The provider intervals exist to throttle the sweep, so assert the throttle
// rather than the constants that encode it.
func TestAShowCheckedTodayIsNotSweptAgain(t *testing.T) {
	show := MediaItem{ID: "tt1000400", Title: "Checked Show", Type: MediaTypeTV}
	now := time.Now().UTC()
	checkedToday := providerCheckStamp{checkedAt: now, ok: true}

	require.False(t, shouldCheckShowWithStamp(&show, TriggerUpdatesPayload{}, 1, 7, checkedToday),
		"a show checked today must not be swept again")
	require.True(t, shouldCheckShowWithStamp(&show, TriggerUpdatesPayload{}, 1, 7,
		providerCheckStamp{checkedAt: now.AddDate(0, 0, -30), ok: true}),
		"a stale stamp must admit the next sweep")
	require.True(t, shouldCheckShowWithStamp(&show, TriggerUpdatesPayload{Force: ptr(true)}, 1, 7, checkedToday),
		"a forced sweep ignores the stamp")
}

func TestCheckAllShowsReportSurfacesPermanentFailures(t *testing.T) {
	setupEventStoreTest(t)
	SaveItem(MediaItem{
		Type:     MediaTypeTV,
		ID:       "tt1000301",
		Title:    "Broken Provider Show",
		TvmazeID: ptr(uint64(98765)),
		Status:   ptr(string(mediaStatusRunning)),
	})
	stubHTTPClient(t, func(*http.Request) *http.Response {
		return jsonResponse(http.StatusInternalServerError, `{}`)
	})

	_, failures := CheckAllShowsReport(context.Background(), t.TempDir(),
		TriggerUpdatesPayload{Force: ptr(true)})
	require.Len(t, failures, 1, "a 500 from the provider is a failure to report")
	require.Contains(t, failures[0].Error(), "Broken Provider Show")
	require.False(t, isBenignBackgroundError(failures[0]),
		"a repeated 500 must raise the persistent warning")
}

func TestCheckAllShowsReportTreatsRateLimitsAsTransient(t *testing.T) {
	setupEventStoreTest(t)
	SaveItem(MediaItem{
		Type:     MediaTypeTV,
		ID:       "tt1000302",
		Title:    "Busy Provider Show",
		TvmazeID: ptr(uint64(98766)),
		Status:   ptr(string(mediaStatusRunning)),
	})
	stubHTTPClient(t, func(*http.Request) *http.Response {
		return jsonResponse(http.StatusTooManyRequests, `{}`)
	})
	previousSleep := tvmazeSleep
	tvmazeSleep = func(context.Context, time.Duration) {}
	t.Cleanup(func() { tvmazeSleep = previousSleep })

	_, failures := CheckAllShowsReport(context.Background(), t.TempDir(),
		TriggerUpdatesPayload{Force: ptr(true)})
	require.NotEmpty(t, failures)
	for _, failure := range failures {
		require.True(t, isBenignBackgroundError(failure),
			"a rate limit is retried next cycle, not a warning: %v", failure)
	}
	require.True(t, isBenignBackgroundError(scanFailure(jobTVMaze, failures)))
}

func TestAnimeSweepFailureHandling(t *testing.T) {
	for _, tc := range []struct {
		name       string
		id         string
		title      string
		statusCode int
		body       string
		force      bool
		wantBenign bool
	}{
		{
			name:       "does not research unmatched titles every pass",
			id:         "tt1000305",
			title:      "Unmatchable Anime Title",
			body:       `{"data":{"Page":{"media":[]}}}`,
			wantBenign: true,
		},
		{
			name:       "reports provider errors",
			id:         "tt1000303",
			title:      "Failing Anime",
			statusCode: http.StatusInternalServerError,
			body:       `{"errors":[{"message":"Internal Server Error."}]}`,
			force:      true,
			wantBenign: false,
		},
	} {
		t.Run(tc.name, func(t *testing.T) {
			baseDir := newTestStorage(t)
			tags := []string{animeTag}
			SaveItem(MediaItem{ID: tc.id, Title: tc.title, Type: MediaTypeTV, Tags: &tags, AddedAt: time.Now().UTC()})

			searches := 0
			stubDefaultAniListEndpoint(t, func(string, uint64, string) (int, string) {
				searches++
				return tc.statusCode, tc.body
			})

			_, failures := CheckAllAnimeWatchOrdersReportErrors(context.Background(), baseDir, tc.force)
			require.NotEmpty(t, failures)
			require.Equal(t, tc.wantBenign, isBenignBackgroundError(failures[0]))
			if !tc.wantBenign {
				require.True(t, strings.Contains(failures[0].Error(), tc.title))
				return
			}
			require.Equal(t, 1, searches)

			_, secondFailures := CheckAllAnimeWatchOrdersReportErrors(context.Background(), baseDir, false)
			require.Empty(t, secondFailures)
			require.Equal(t, 1, searches)
		})
	}
}

func TestWatchOrderSeasonCountIssuesFlagUnairedSeasonCounts(t *testing.T) {
	setupEventStoreTest(t)
	tags := []string{animeTag}
	SaveItem(MediaItem{
		ID:         "tt1000401",
		Title:      "Phantom Season",
		Type:       MediaTypeTV,
		Tags:       &tags,
		Progress:   ptr(uint32(3)),
		TotalUnits: ptr(uint32(4)),
		Status:     ptr(string(mediaStatusUpcoming)),
	})

	record := WatchOrderRecord{
		AniListID:   150001,
		WatchlistID: "tt1000401",
		Title:       "Phantom Season",
		Items: []WatchOrderStoredEntry{
			EntryFromNode(WatchOrderNode{ID: 150001, TitleEnglish: "Phantom Season", Format: anilist.MediaFormatTv,
				Status: anilist.MediaStatusFinished, StartDate: "2020-01-01"}, WatchOrderSectionMain, 0, false, ""),
			EntryFromNode(WatchOrderNode{ID: 150002, TitleEnglish: "Phantom Season Season 2", Format: anilist.MediaFormatTv,
				Status: anilist.MediaStatusFinished, StartDate: "2021-01-01"}, WatchOrderSectionMain, 0, false, ""),
			EntryFromNode(WatchOrderNode{ID: 150003, TitleEnglish: "Phantom Season Season 3", Format: anilist.MediaFormatTv,
				Status: anilist.MediaStatusFinished, StartDate: "2022-01-01"}, WatchOrderSectionMain, 0, false, ""),
			EntryFromNode(WatchOrderNode{ID: 150004, TitleEnglish: "Phantom Season Season 4", Format: anilist.MediaFormatTv,
				Status: anilist.MediaStatusNotYetReleased, StartDate: "2027-01-01"}, WatchOrderSectionMain, 0, false, ""),
		},
	}
	require.NoError(t, SaveWatchOrderRecord(getBaseDir(), record))

	issues, err := WatchOrderSeasonCountIssues(getBaseDir())
	require.NoError(t, err)
	require.Len(t, issues, 1)
	require.Equal(t, "tt1000401", issues[0].WatchlistID)
	require.Equal(t, uint32(4), issues[0].TotalUnits)
	require.Equal(t, uint32(3), issues[0].AiredSeasons)

	item := GetItem("tt1000401")
	require.NotNil(t, item)
	item.TotalUnits = ptr(uint32(3))
	SaveItem(*item)
	issues, err = WatchOrderSeasonCountIssues(getBaseDir())
	require.NoError(t, err)
	require.Empty(t, issues)

	// Progress above the aired count is a deliberate floor, not a phantom
	// release: the user has marked seasons the record has not caught up with.
	item = GetItem("tt1000401")
	require.NotNil(t, item)
	item.Progress = ptr(uint32(4))
	item.TotalUnits = ptr(uint32(4))
	SaveItem(*item)
	issues, err = WatchOrderSeasonCountIssues(getBaseDir())
	require.NoError(t, err)
	require.Empty(t, issues)
}

func TestWatchOrderSeasonCountIssuesIgnoresUnrelatedRecord(t *testing.T) {
	setupEventStoreTest(t)
	tags := []string{animeTag}
	SaveItem(MediaItem{
		ID:         "tt1000402",
		Title:      "Example Series D",
		Type:       MediaTypeTV,
		Tags:       &tags,
		Progress:   ptr(uint32(1)),
		TotalUnits: ptr(uint32(2)),
	})
	require.NoError(t, SaveWatchOrderRecord(getBaseDir(), girlfriendsFranchiseRecordForID("tt1000402", "Example Series D")))

	issues, err := WatchOrderSeasonCountIssues(getBaseDir())
	require.NoError(t, err)
	require.Empty(t, issues, "an unrelated show's watch order must not flag season count issues")
}

func girlfriendsFranchiseRecordForID(watchlistID, title string) WatchOrderRecord {
	record := girlfriendsFranchiseRecord()
	record.WatchlistID = watchlistID
	record.Title = title
	return record
}
