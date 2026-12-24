package watchlist

import (
	"net/http"
	"testing"
	"time"

	catalogue "github.com/actions-bot-builder/dotfiles/watchlistd/catalogue"
	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	storage "github.com/actions-bot-builder/dotfiles/watchlistd/storage"
	"github.com/stretchr/testify/require"
)

func init() {
	catalogue.CandidateDelay = 0
}

func stubTVMazeOK(t *testing.T, body string) {
	t.Helper()
	stubHTTPClient(t, func(*http.Request) *http.Response {
		return jsonResponse(http.StatusOK, body)
	})
}

func TestShouldCheckShow(t *testing.T) {
	newTestStorage(t)
	now := time.Now().UTC()
	daysAgo := func(days int) time.Time { return now.AddDate(0, 0, -days) }
	futureRelease := now.AddDate(0, 0, 30).Format(time.DateOnly)
	storage.AddIgnored("tt1000030")

	const intervalDays, fullScanIntervalDays = 5, 7
	routine := func(want bool) *bool { return &want }

	for _, tc := range []struct {
		name        string
		item        core.MediaItem
		checkedDays int // -1 leaves the show unchecked
		opts        core.TriggerUpdatesPayload
		want        bool
		wantRoutine *bool
	}{
		{
			name:        "running show inside routine interval",
			item:        core.MediaItem{ID: "tt1000003", Type: core.MediaTypeTV, Status: statusPtr(core.MediaStatusRunning)},
			checkedDays: 2,
		},
		{
			name:        "running show past routine interval",
			item:        core.MediaItem{ID: "tt1000004", Type: core.MediaTypeTV, Status: statusPtr(core.MediaStatusRunning)},
			checkedDays: 6,
			want:        true,
		},
		{
			name:        "force bypasses throttle",
			item:        core.MediaItem{ID: "tt1000031", Type: core.MediaTypeTV, Status: statusPtr(core.MediaStatusRunning)},
			checkedDays: 2,
			opts:        core.TriggerUpdatesPayload{Force: ptr(true)},
			want:        true,
		},
		{
			name:        "ended show inside full scan interval",
			item:        core.MediaItem{ID: "tt1000005", Type: core.MediaTypeTV, Status: statusPtr(core.MediaStatusEnded)},
			checkedDays: 3,
			want:        false,
		},
		{
			name:        "ended show past full scan interval",
			item:        core.MediaItem{ID: "tt1000006", Type: core.MediaTypeTV, Status: statusPtr(core.MediaStatusEnded)},
			checkedDays: 8,
			want:        true,
		},
		{
			name:        "ended show with include flag",
			item:        core.MediaItem{ID: "tt1000007", Type: core.MediaTypeTV, Status: statusPtr(core.MediaStatusEnded)},
			checkedDays: 2,
			opts:        core.TriggerUpdatesPayload{IncludeEnded: ptr(true)},
			want:        true,
		},
		{
			name:        "future release inside full scan interval",
			item:        core.MediaItem{ID: "tt1000025", Type: core.MediaTypeTV, NextReleaseDate: ptr(futureRelease)},
			checkedDays: 3,
			wantRoutine: routine(false),
		},
		{
			name:        "future release with include flag",
			item:        core.MediaItem{ID: "tt1000026", Type: core.MediaTypeTV, NextReleaseDate: ptr(futureRelease)},
			checkedDays: 3,
			opts:        core.TriggerUpdatesPayload{IncludeFuture: ptr(true)},
			want:        true,
			wantRoutine: routine(false),
		},
		{
			name: "ignored via item flag",
			item: core.MediaItem{ID: "tt1000032", Type: core.MediaTypeTV, Status: statusPtr(core.MediaStatusRunning),
				IsIgnored: ptr(true)},
			checkedDays: 20,
		},
		{
			name:        "ignored via registry",
			item:        core.MediaItem{ID: "tt1000030", Type: core.MediaTypeTV, Status: statusPtr(core.MediaStatusRunning)},
			checkedDays: 20,
		},
		{
			name:        "force overrides registry ignore",
			item:        core.MediaItem{ID: "tt1000030", Type: core.MediaTypeTV, Status: statusPtr(core.MediaStatusRunning)},
			checkedDays: 20,
			opts:        core.TriggerUpdatesPayload{Force: ptr(true)},
			want:        true,
		},
		{
			name:        "never checked",
			item:        core.MediaItem{ID: "tt1000009", Type: core.MediaTypeTV, Status: statusPtr(core.MediaStatusRunning)},
			checkedDays: -1,
			want:        true,
		},
		{
			name:        "movies are never scanned",
			item:        core.MediaItem{ID: "tt1000028", Type: core.MediaTypeMovie},
			checkedDays: -1,
			wantRoutine: routine(false),
		},
	} {
		t.Run(tc.name, func(t *testing.T) {
			if tc.checkedDays >= 0 {
				core.RecordItemChecked(tc.item.ID, daysAgo(tc.checkedDays))
			}
			// Read the stamp the same way a scan does: the per-machine cache,
			// not the item.
			lastChecked, hasCheck := core.GetItemLastChecked(tc.item.ID)
			require.Equal(t, tc.want, catalogue.ShouldCheckShowWithStamp(&tc.item, tc.opts, intervalDays, fullScanIntervalDays,
				core.ProviderCheckStamp{CheckedAt: lastChecked, Ok: hasCheck}))
			if tc.wantRoutine != nil {
				require.Equal(t, *tc.wantRoutine, catalogue.IsRoutineScanCandidate(&tc.item))
			}
		})
	}
}

func TestIsRoutineScanCandidateKeepsTrackedShowWithFuturePremiere(t *testing.T) {
	future := time.Now().UTC().AddDate(0, 0, 30).Format(time.DateOnly)
	tracked := core.MediaItem{ID: "tt1000015", Type: core.MediaTypeTV, Status: statusPtr(core.MediaStatusRunning),
		NextReleaseDate: ptr(future), TrackNextSeason: ptr(true)}
	require.True(t, catalogue.IsRoutineScanCandidate(&tracked),
		"a tracked show must stay on the routine cadence so its premiere is noticed on time")

	untracked := tracked
	untracked.TrackNextSeason = nil
	require.False(t, catalogue.IsRoutineScanCandidate(&untracked))
}
