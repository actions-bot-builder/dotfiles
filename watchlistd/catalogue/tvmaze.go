// TVMaze client: show search, episodes and season metadata.

package catalogue

import (
	"context"
	"errors"
	"fmt"
	"log/slog"
	"net/http"
	"sort"
	"sync/atomic"
	"time"

	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray"
	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	storage "github.com/actions-bot-builder/dotfiles/watchlistd/storage"
	watchorder "github.com/actions-bot-builder/dotfiles/watchlistd/watchorder"
	"github.com/samber/lo"
)

var IsCheckAllRunning atomic.Bool

func defaultTVMazeClient() *TVMazeClient {
	return NewTVMazeClient(core.HttpClient)
}

func CloseIdleConnections() {
	if core.HttpClient != nil {
		core.HttpClient.CloseIdleConnections()
	}
	http.DefaultClient.CloseIdleConnections()
	watchorder.CloseIdleAniListConnections()
}

var (
	TvmazeSleep    = func(ctx context.Context, d time.Duration) { omnitray.SleepContext(ctx, d) }
	CandidateDelay = 500 * time.Millisecond
)

// RefreshShowTVMaze updates the item from TVMaze. Non-TV items are never sent
// to the provider.
func RefreshShowTVMaze(ctx context.Context, item *core.MediaItem) bool {
	changed, _ := RefreshShowTVMazeStatus(ctx, item)
	return changed
}

func RefreshShowTVMazeStatus(ctx context.Context, item *core.MediaItem) (bool, bool) {
	changed, completed, _ := refreshShowTVMazeResult(ctx, item)
	return changed, completed
}

func refreshShowTVMazeResult(ctx context.Context, item *core.MediaItem) (bool, bool, error) {
	return refreshShowTVMazeResultWithSeasonOwner(ctx, item, nil)
}

func IsRoutineScanCandidate(item *core.MediaItem) bool {
	if !item.IsTV() {
		return false
	}
	if item.HasStatus(core.MediaStatusEnded) {
		return false
	}
	today := time.Now().UTC().Format(time.DateOnly)
	if item.NextReleaseDate != nil && *item.NextReleaseDate > today && !core.WantsNextSeason(item) {
		return false
	}
	return true
}

// True when AniList owns this anime's status and release dates; TVMaze cannot
// reliably represent later anime seasons or airing state.
func animeSeasonTracking(item core.MediaItem) bool {
	if !core.IsAnimeTagged(item) {
		return false
	}
	return item.TrackNextSeason != nil || item.NextReleaseDate != nil ||
		item.NextReleaseUnit != nil || item.HasStatus(core.MediaStatusAiring)
}

func ShouldCheckShowWithStamp(item *core.MediaItem, opts core.TriggerUpdatesPayload, intervalDays, fullScanIntervalDays int, stamp core.ProviderCheckStamp) bool {
	if !item.IsTV() {
		return false
	}
	if (item.IsIgnored != nil && *item.IsIgnored) || storage.IsIgnored(item.ID) {
		if opts.Force == nil || !*opts.Force {
			return false
		}
	}
	if opts.Force != nil && *opts.Force {
		return true
	}

	if !stamp.Ok {
		return true
	}
	lastChecked := stamp.CheckedAt

	isEnded := item.HasStatus(core.MediaStatusEnded)
	if isEnded && opts.IncludeEnded != nil && *opts.IncludeEnded {
		return true
	}

	today := time.Now().UTC().Format(time.DateOnly)
	hasFuture := item.NextReleaseDate != nil && *item.NextReleaseDate > today
	if hasFuture && opts.IncludeFuture != nil && *opts.IncludeFuture {
		return true
	}

	targetInterval := fullScanIntervalDays
	if IsRoutineScanCandidate(item) {
		targetInterval = intervalDays
	}

	cutoff := time.Now().UTC().AddDate(0, 0, -targetInterval)
	return !lastChecked.After(cutoff)
}

// batchUpdateSelection returns the tracked series count and the shows a scan
// with `opts` would refresh, least-recently-checked first. The preview endpoint
// and the scan share it so the desktop dialog's count cannot drift from the work
// the daemon actually does.
func BatchUpdateSelection(opts core.TriggerUpdatesPayload) (int, []*core.MediaItem) {
	items := storage.LoadItemsMetadata()
	intervalDays := storage.GetUpdateIntervalDays()
	fullScanIntervalDays := storage.GetFullScanIntervalDays()
	ids := make([]string, 0, len(items))
	tracked := 0
	for i := range items {
		ids = append(ids, items[i].ID)
		if items[i].IsTV() {
			tracked++
		}
	}
	checkedAt := core.LoadProviderCheckTimes(core.GetChecksCachePath(), ids)

	candidates := lo.FilterMap(items, func(_ core.MediaItem, i int) (*core.MediaItem, bool) {
		stamp := checkedAt[core.CleanID(items[i].ID)]
		return &items[i], ShouldCheckShowWithStamp(&items[i], opts, intervalDays,
			fullScanIntervalDays, stamp)
	})

	sort.Slice(candidates, func(i, j int) bool {
		a := checkedAt[core.CleanID(candidates[i].ID)]
		b := checkedAt[core.CleanID(candidates[j].ID)]
		if !a.Ok && b.Ok {
			return true
		}
		if a.Ok && !b.Ok {
			return false
		}
		if a.Ok && b.Ok && !a.CheckedAt.Equal(b.CheckedAt) {
			return a.CheckedAt.Before(b.CheckedAt)
		}
		return candidates[i].ID < candidates[j].ID
	})
	return tracked, candidates
}

func CheckAllShows(ctx context.Context, repoPath string, opts core.TriggerUpdatesPayload) int {
	updated, _ := CheckAllShowsReport(ctx, repoPath, opts)
	return updated
}

func CheckAllShowsReport(ctx context.Context, repoPath string, opts core.TriggerUpdatesPayload) (int, []error) {
	if !IsCheckAllRunning.CompareAndSwap(false, true) {
		slog.Warn("Watchlist: TVMaze check already in progress, skipping concurrent run")
		return 0, nil
	}
	defer IsCheckAllRunning.Store(false)

	_, candidates := BatchUpdateSelection(opts)

	updatedCount := 0
	calendarNeedsSync := false
	var failures []error
	var seasonOwner func(core.MediaItem) bool
	if len(candidates) > 0 {
		seasonOwner = watchorder.WatchOrderOwnedSeasons(core.GetBaseDir())
	}

	for _, cand := range candidates {
		if ctx.Err() != nil {
			slog.Debug("CheckAllShows cancelled")
			break
		}
		fresh := storage.GetItem(cand.ID)
		if fresh == nil {
			continue
		}
		before := core.CloneMediaItem(*fresh)

		changed, completed, refreshErr := refreshShowTVMazeResultWithSeasonOwner(ctx, fresh, seasonOwner)
		if refreshErr != nil {
			failures = append(failures, fmt.Errorf("%s: %w", fresh.Title, refreshErr))
		}
		persisted := true
		if changed {
			persisted = storage.UpdateItemTVMazeMetadataForJob(ctx, before, *fresh)
			if persisted {
				updatedCount++
				calendarNeedsSync = true
				slog.Info("TVMaze updated show", "title", fresh.Title, "next_release", fresh.NextReleaseDate)
			} else {
				failures = append(failures,
					fmt.Errorf("%s: updated metadata could not be saved", fresh.Title))
			}
		}
		if completed && persisted {
			core.RecordItemChecked(fresh.ID, time.Now().UTC())
		}
		if CandidateDelay > 0 {
			omnitray.SleepContext(ctx, CandidateDelay)
		}
	}

	if calendarNeedsSync {
		if err := SyncCalendar(ctx, repoPath, false); err != nil {
			if errors.Is(err, core.ErrCalendarPublishDeferred) {
				slog.Debug("Watchlist: calendar publish deferred until dotfiles sync completes")
			} else {
				slog.Error("Watchlist: calendar sync after TVMaze updates failed", "error", err)
				failures = append(failures, fmt.Errorf("calendar sync: %w", err))
			}
		}
	}

	return updatedCount, failures
}
