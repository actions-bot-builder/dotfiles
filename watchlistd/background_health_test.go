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
	app "github.com/actions-bot-builder/dotfiles/watchlistd/app"
	catalogue "github.com/actions-bot-builder/dotfiles/watchlistd/catalogue"
	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	storage "github.com/actions-bot-builder/dotfiles/watchlistd/storage"
	watchorder "github.com/actions-bot-builder/dotfiles/watchlistd/watchorder"
	"github.com/stretchr/testify/require"
)

func TestBackgroundHealthOnlyWarnsForPermanentFailures(t *testing.T) {
	var health core.BackgroundHealth

	require.False(t, health.Fail(core.JobAniList,
		fmt.Errorf("%w: remaining titles resume next pass", core.ErrAniListRateLimited)))
	require.False(t, health.Fail(core.JobTVMaze, fmt.Errorf("%w: 429", core.ErrProviderTransient)))
	require.False(t, health.Fail(core.JobCalendar, context.Canceled))
	require.False(t, health.Warning(), "transient failures must not raise the persistent warning")

	require.True(t, health.Fail(core.JobAniList, errors.New("anilist: relations fetch failed")))
	require.True(t, health.Warning())
	require.Contains(t, health.Summary(), "anilist")

	require.False(t, health.Fail(core.JobAniList, errors.New("anilist: relations fetch failed")),
		"an unchanged failure must not repeat the warning")

	require.True(t, health.Succeed(core.JobAniList))
	require.False(t, health.Warning(), "a successful pass must clear the warning")
	require.False(t, health.Succeed(core.JobAniList))
}

func TestDataIntegrityJobsBecomeVisibleOnTheFirstFailure(t *testing.T) {
	var health core.BackgroundHealth
	err := errors.New("marked media folder is unavailable: 23 published items would disappear")

	require.True(t, core.ReportOperationalIssue(context.Background(), &health, core.JobLocalAvailability,
		"Local media availability export failed", err))
	require.False(t, core.ReportOperationalIssue(context.Background(), &health, core.JobLocalAvailability,
		"Local media availability export failed", err),
		"an unchanged failure must not resend a desktop notification")

	var availability core.BackgroundHealthStatus
	for _, job := range health.Snapshot() {
		if job.Name == core.JobLocalAvailability {
			availability = job
			break
		}
	}
	require.Equal(t, core.BackgroundStatusFailing, availability.Status)
	require.Equal(t, 2, availability.ConsecutiveFailures)
	require.Contains(t, availability.Message, "23 published items")

	require.True(t, health.Succeed(core.JobLocalAvailability))
	require.False(t, health.Warning())

	require.True(t, core.ReportOperationalIssue(context.Background(), &health, core.JobWatchOrderCounts,
		"Anime watch-order counts need attention", errors.New("unaired season was counted")))
	for _, job := range health.Snapshot() {
		if job.Name == core.JobWatchOrderCounts {
			require.Equal(t, core.BackgroundStatusFailing, job.Status)
			require.Equal(t, 1, job.ConsecutiveFailures)
		}
	}
}

func TestScanFailureIgnoresTransientPassFailures(t *testing.T) {
	transient := app.ScanFailure(core.JobAniList, []error{
		fmt.Errorf("%w: remaining titles resume next pass", core.ErrAniListRateLimited),
		fmt.Errorf("%w: 429", core.ErrProviderTransient),
	})
	require.True(t, core.IsBenignBackgroundError(transient))

	mixed := app.ScanFailure(core.JobAniList, []error{
		errors.New("anilist: relations fetch failed"),
		fmt.Errorf("%w: 429", core.ErrProviderTransient),
	})
	require.False(t, core.IsBenignBackgroundError(mixed))
	require.Contains(t, mixed.Error(), "relations fetch failed")
}

func TestMissingAniListTitleDoesNotRaiseTheWarning(t *testing.T) {
	var health core.BackgroundHealth
	missing := fmt.Errorf("%w: title %q", core.ErrAniListTitleMissing, "Prison School (TV Series 2015–2016) - IMDb")
	require.True(t, core.IsBenignBackgroundError(missing))
	require.False(t, health.Fail(core.JobAniList, app.ScanFailure(core.JobAniList, []error{missing})))
	require.False(t, health.Warning(), "an unmatched title is not the daemon failing")

	erroring := errors.New("anilist relations for id 1: 500")
	require.True(t, health.Fail(core.JobAniList, app.ScanFailure(core.JobAniList, []error{missing, erroring})))
	require.True(t, health.Warning())
	require.Contains(t, health.Summary(), "500")
	require.NotContains(t, health.Summary(), "anilist: anilist:",
		"the job is named once, by the summary")
}

// The provider intervals exist to throttle the sweep, so assert the throttle
// rather than the constants that encode it.
func TestAShowCheckedTodayIsNotSweptAgain(t *testing.T) {
	show := core.MediaItem{ID: "tt1000400", Title: "Checked Show", Type: core.MediaTypeTV}
	now := time.Now().UTC()
	checkedToday := core.ProviderCheckStamp{CheckedAt: now, Ok: true}

	require.False(t, catalogue.ShouldCheckShowWithStamp(&show, core.TriggerUpdatesPayload{}, 1, 7, checkedToday),
		"a show checked today must not be swept again")
	require.True(t, catalogue.ShouldCheckShowWithStamp(&show, core.TriggerUpdatesPayload{}, 1, 7,
		core.ProviderCheckStamp{CheckedAt: now.AddDate(0, 0, -30), Ok: true}),
		"a stale stamp must admit the next sweep")
	require.True(t, catalogue.ShouldCheckShowWithStamp(&show, core.TriggerUpdatesPayload{Force: ptr(true)}, 1, 7, checkedToday),
		"a forced sweep ignores the stamp")
}

func TestCheckAllShowsReportSurfacesPermanentFailures(t *testing.T) {
	setupEventStoreTest(t)
	storage.SaveItem(core.MediaItem{
		Type:     core.MediaTypeTV,
		ID:       "tt1000301",
		Title:    "Broken Provider Show",
		TvmazeID: ptr(uint64(98765)),
		Status:   ptr(string(core.MediaStatusRunning)),
	})
	stubHTTPClient(t, func(*http.Request) *http.Response {
		return jsonResponse(http.StatusInternalServerError, `{}`)
	})

	_, failures := catalogue.CheckAllShowsReport(context.Background(), t.TempDir(),
		core.TriggerUpdatesPayload{Force: ptr(true)})
	require.Len(t, failures, 1, "a 500 from the provider is a failure to report")
	require.Contains(t, failures[0].Error(), "Broken Provider Show")
	require.False(t, core.IsBenignBackgroundError(failures[0]),
		"a repeated 500 must raise the persistent warning")
}

func TestCheckAllShowsReportTreatsRateLimitsAsTransient(t *testing.T) {
	setupEventStoreTest(t)
	storage.SaveItem(core.MediaItem{
		Type:     core.MediaTypeTV,
		ID:       "tt1000302",
		Title:    "Busy Provider Show",
		TvmazeID: ptr(uint64(98766)),
		Status:   ptr(string(core.MediaStatusRunning)),
	})
	stubHTTPClient(t, func(*http.Request) *http.Response {
		return jsonResponse(http.StatusTooManyRequests, `{}`)
	})
	previousSleep := catalogue.TvmazeSleep
	catalogue.TvmazeSleep = func(context.Context, time.Duration) {}
	t.Cleanup(func() { catalogue.TvmazeSleep = previousSleep })

	_, failures := catalogue.CheckAllShowsReport(context.Background(), t.TempDir(),
		core.TriggerUpdatesPayload{Force: ptr(true)})
	require.NotEmpty(t, failures)
	for _, failure := range failures {
		require.True(t, core.IsBenignBackgroundError(failure),
			"a rate limit is retried next cycle, not a warning: %v", failure)
	}
	require.True(t, core.IsBenignBackgroundError(app.ScanFailure(core.JobTVMaze, failures)))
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
			tags := []string{core.AnimeTag}
			storage.SaveItem(core.MediaItem{ID: tc.id, Title: tc.title, Type: core.MediaTypeTV, Tags: &tags, AddedAt: time.Now().UTC()})

			searches := 0
			stubDefaultAniListEndpoint(t, func(string, uint64, string) (int, string) {
				searches++
				return tc.statusCode, tc.body
			})

			_, failures := watchorder.CheckAllAnimeWatchOrdersReportErrors(context.Background(), baseDir, tc.force)
			require.NotEmpty(t, failures)
			require.Equal(t, tc.wantBenign, core.IsBenignBackgroundError(failures[0]))
			if !tc.wantBenign {
				require.True(t, strings.Contains(failures[0].Error(), tc.title))
				return
			}
			require.Equal(t, 1, searches)

			_, secondFailures := watchorder.CheckAllAnimeWatchOrdersReportErrors(context.Background(), baseDir, false)
			require.Empty(t, secondFailures)
			require.Equal(t, 1, searches)
		})
	}
}

func TestWatchOrderSeasonCountIssuesFlagUnairedSeasonCounts(t *testing.T) {
	setupEventStoreTest(t)
	tags := []string{core.AnimeTag}
	storage.SaveItem(core.MediaItem{
		ID:         "tt1000401",
		Title:      "Phantom Season",
		Type:       core.MediaTypeTV,
		Tags:       &tags,
		Progress:   ptr(uint32(3)),
		TotalUnits: ptr(uint32(4)),
		Status:     ptr(string(core.MediaStatusUpcoming)),
	})

	record := watchorder.WatchOrderRecord{
		AniListID:   150001,
		WatchlistID: "tt1000401",
		Title:       "Phantom Season",
		Items: []watchorder.WatchOrderStoredEntry{
			watchorder.EntryFromNode(watchorder.WatchOrderNode{ID: 150001, TitleEnglish: "Phantom Season", Format: anilist.MediaFormatTv,
				Status: anilist.MediaStatusFinished, StartDate: "2020-01-01"}, watchorder.WatchOrderSectionMain, 0, false, ""),
			watchorder.EntryFromNode(watchorder.WatchOrderNode{ID: 150002, TitleEnglish: "Phantom Season Season 2", Format: anilist.MediaFormatTv,
				Status: anilist.MediaStatusFinished, StartDate: "2021-01-01"}, watchorder.WatchOrderSectionMain, 0, false, ""),
			watchorder.EntryFromNode(watchorder.WatchOrderNode{ID: 150003, TitleEnglish: "Phantom Season Season 3", Format: anilist.MediaFormatTv,
				Status: anilist.MediaStatusFinished, StartDate: "2022-01-01"}, watchorder.WatchOrderSectionMain, 0, false, ""),
			watchorder.EntryFromNode(watchorder.WatchOrderNode{ID: 150004, TitleEnglish: "Phantom Season Season 4", Format: anilist.MediaFormatTv,
				Status: anilist.MediaStatusNotYetReleased, StartDate: "2027-01-01"}, watchorder.WatchOrderSectionMain, 0, false, ""),
		},
	}
	require.NoError(t, app.SaveWatchOrderRecord(core.GetBaseDir(), record))

	issues, err := watchorder.WatchOrderSeasonCountIssues(core.GetBaseDir())
	require.NoError(t, err)
	require.Len(t, issues, 1)
	require.Equal(t, "tt1000401", issues[0].WatchlistID)
	require.Equal(t, uint32(4), issues[0].TotalUnits)
	require.Equal(t, uint32(3), issues[0].AiredSeasons)

	item := storage.GetItem("tt1000401")
	require.NotNil(t, item)
	item.TotalUnits = ptr(uint32(3))
	storage.SaveItem(*item)
	issues, err = watchorder.WatchOrderSeasonCountIssues(core.GetBaseDir())
	require.NoError(t, err)
	require.Empty(t, issues)

	// Progress above the aired count is a deliberate floor, not a phantom
	// release: the user has marked seasons the record has not caught up with.
	item = storage.GetItem("tt1000401")
	require.NotNil(t, item)
	item.Progress = ptr(uint32(4))
	item.TotalUnits = ptr(uint32(4))
	storage.SaveItem(*item)
	issues, err = watchorder.WatchOrderSeasonCountIssues(core.GetBaseDir())
	require.NoError(t, err)
	require.Empty(t, issues)
}

func TestWatchOrderSeasonCountIssuesIgnoresUnrelatedRecord(t *testing.T) {
	setupEventStoreTest(t)
	tags := []string{core.AnimeTag}
	storage.SaveItem(core.MediaItem{
		ID:         "tt1000402",
		Title:      "Example Series D",
		Type:       core.MediaTypeTV,
		Tags:       &tags,
		Progress:   ptr(uint32(1)),
		TotalUnits: ptr(uint32(2)),
	})
	require.NoError(t, app.SaveWatchOrderRecord(core.GetBaseDir(), girlfriendsFranchiseRecordForID("tt1000402", "Example Series D")))

	issues, err := watchorder.WatchOrderSeasonCountIssues(core.GetBaseDir())
	require.NoError(t, err)
	require.Empty(t, issues, "an unrelated show's watch order must not flag season count issues")
}

func girlfriendsFranchiseRecordForID(watchlistID, title string) watchorder.WatchOrderRecord {
	record := girlfriendsFranchiseRecord()
	record.WatchlistID = watchlistID
	record.Title = title
	return record
}
