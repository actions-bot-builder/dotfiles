package watchlist

import (
	"net/http"
	"testing"
	"time"

	"github.com/stretchr/testify/require"
)

func init() {
	candidateDelay = 0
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
	AddIgnored("tt1000030")

	const intervalDays, fullScanIntervalDays = 5, 7
	routine := func(want bool) *bool { return &want }

	for _, tc := range []struct {
		name        string
		item        MediaItem
		checkedDays int // -1 leaves the show unchecked
		opts        TriggerUpdatesPayload
		want        bool
		wantRoutine *bool
	}{
		{
			name:        "running show inside routine interval",
			item:        MediaItem{ID: "tt1000003", Type: MediaTypeTV, Status: statusPtr(mediaStatusRunning)},
			checkedDays: 2,
		},
		{
			name:        "running show past routine interval",
			item:        MediaItem{ID: "tt1000004", Type: MediaTypeTV, Status: statusPtr(mediaStatusRunning)},
			checkedDays: 6,
			want:        true,
		},
		{
			name:        "force bypasses throttle",
			item:        MediaItem{ID: "tt1000031", Type: MediaTypeTV, Status: statusPtr(mediaStatusRunning)},
			checkedDays: 2,
			opts:        TriggerUpdatesPayload{Force: ptr(true)},
			want:        true,
		},
		{
			name:        "ended show inside full scan interval",
			item:        MediaItem{ID: "tt1000005", Type: MediaTypeTV, Status: statusPtr(mediaStatusEnded)},
			checkedDays: 3,
			want:        false,
		},
		{
			name:        "ended show past full scan interval",
			item:        MediaItem{ID: "tt1000006", Type: MediaTypeTV, Status: statusPtr(mediaStatusEnded)},
			checkedDays: 8,
			want:        true,
		},
		{
			name:        "ended show with include flag",
			item:        MediaItem{ID: "tt1000007", Type: MediaTypeTV, Status: statusPtr(mediaStatusEnded)},
			checkedDays: 2,
			opts:        TriggerUpdatesPayload{IncludeEnded: ptr(true)},
			want:        true,
		},
		{
			name:        "future release inside full scan interval",
			item:        MediaItem{ID: "tt1000025", Type: MediaTypeTV, NextReleaseDate: ptr(futureRelease)},
			checkedDays: 3,
			wantRoutine: routine(false),
		},
		{
			name:        "future release with include flag",
			item:        MediaItem{ID: "tt1000026", Type: MediaTypeTV, NextReleaseDate: ptr(futureRelease)},
			checkedDays: 3,
			opts:        TriggerUpdatesPayload{IncludeFuture: ptr(true)},
			want:        true,
			wantRoutine: routine(false),
		},
		{
			name: "ignored via item flag",
			item: MediaItem{ID: "tt1000032", Type: MediaTypeTV, Status: statusPtr(mediaStatusRunning),
				IsIgnored: ptr(true)},
			checkedDays: 20,
		},
		{
			name:        "ignored via registry",
			item:        MediaItem{ID: "tt1000030", Type: MediaTypeTV, Status: statusPtr(mediaStatusRunning)},
			checkedDays: 20,
		},
		{
			name:        "force overrides registry ignore",
			item:        MediaItem{ID: "tt1000030", Type: MediaTypeTV, Status: statusPtr(mediaStatusRunning)},
			checkedDays: 20,
			opts:        TriggerUpdatesPayload{Force: ptr(true)},
			want:        true,
		},
		{
			name:        "never checked",
			item:        MediaItem{ID: "tt1000009", Type: MediaTypeTV, Status: statusPtr(mediaStatusRunning)},
			checkedDays: -1,
			want:        true,
		},
		{
			name:        "movies are never scanned",
			item:        MediaItem{ID: "tt1000028", Type: MediaTypeMovie},
			checkedDays: -1,
			wantRoutine: routine(false),
		},
	} {
		t.Run(tc.name, func(t *testing.T) {
			if tc.checkedDays >= 0 {
				RecordItemChecked(tc.item.ID, daysAgo(tc.checkedDays))
			}
			// Read the stamp the same way a scan does: the per-machine cache,
			// not the item.
			lastChecked, hasCheck := GetItemLastChecked(tc.item.ID)
			require.Equal(t, tc.want, shouldCheckShowWithStamp(&tc.item, tc.opts, intervalDays, fullScanIntervalDays,
				providerCheckStamp{checkedAt: lastChecked, ok: hasCheck}))
			if tc.wantRoutine != nil {
				require.Equal(t, *tc.wantRoutine, isRoutineScanCandidate(&tc.item))
			}
		})
	}
}

func TestIsRoutineScanCandidateKeepsTrackedShowWithFuturePremiere(t *testing.T) {
	future := time.Now().UTC().AddDate(0, 0, 30).Format(time.DateOnly)
	tracked := MediaItem{ID: "tt1000015", Type: MediaTypeTV, Status: statusPtr(mediaStatusRunning),
		NextReleaseDate: ptr(future), TrackNextSeason: ptr(true)}
	require.True(t, isRoutineScanCandidate(&tracked),
		"a tracked show must stay on the routine cadence so its premiere is noticed on time")

	untracked := tracked
	untracked.TrackNextSeason = nil
	require.False(t, isRoutineScanCandidate(&untracked))
}
