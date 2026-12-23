// TVMaze client: show search, episodes and season metadata.

package watchlist

import (
	"context"
	"errors"
	"fmt"
	"log/slog"
	"net/http"
	"slices"
	"sort"
	"strings"
	"sync/atomic"
	"time"

	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray"
	"github.com/samber/lo"
)

var (
	httpClient = &http.Client{
		Timeout: 15 * time.Second,
		Transport: &http.Transport{
			MaxIdleConns:        4,
			MaxIdleConnsPerHost: 2,
			IdleConnTimeout:     10 * time.Second,
		},
	}
	isCheckAllRunning atomic.Bool
)

// genreTagOverrides returns the tags the user removed for an item, when the
// configured store persists them. Refreshes that run without a store (unit
// tests, previews) have no overrides to honour.
func genreTagOverrides(id string) []string {
	store := currentEventStore()
	if store == nil {
		return nil
	}
	overrides, err := store.TagOverrides(context.Background(), id)
	if err != nil {
		slog.Warn("Failed to read tag overrides", "id", id, "error", err)
		return nil
	}
	return overrides
}

func defaultTVMazeClient() *TVMazeClient {
	return NewTVMazeClient(httpClient)
}

func CloseIdleConnections() {
	if httpClient != nil {
		httpClient.CloseIdleConnections()
	}
	http.DefaultClient.CloseIdleConnections()
	closeIdleAniListConnections()
}

var (
	tvmazeSleep    = func(ctx context.Context, d time.Duration) { omnitray.SleepContext(ctx, d) }
	candidateDelay = 500 * time.Millisecond
)

// RefreshShowTVMaze updates the item from TVMaze. Non-TV items are never sent
// to the provider.
func RefreshShowTVMaze(ctx context.Context, item *MediaItem) bool {
	changed, _ := refreshShowTVMaze(ctx, item)
	return changed
}

func refreshShowTVMaze(ctx context.Context, item *MediaItem) (bool, bool) {
	changed, completed, _ := refreshShowTVMazeResult(ctx, item)
	return changed, completed
}

func refreshShowTVMazeResult(ctx context.Context, item *MediaItem) (bool, bool, error) {
	return refreshShowTVMazeResultWithSeasonOwner(ctx, item, nil)
}

// equalTagSlices compares two optional tag lists, treating nil and empty as
// the same so a merge that adds nothing does not mark the item changed.
func equalTagSlices(a, b *[]string) bool {
	left, right := []string{}, []string{}
	if a != nil {
		left = *a
	}
	if b != nil {
		right = *b
	}
	return slices.Equal(left, right)
}

func reopenAfterNewEpisodes(item *MediaItem, latestAiredDate string) bool {
	if !item.IsTV() || !item.IsCompleted() || latestAiredDate == "" {
		return false
	}
	// Only an episode that aired since the last sync is new to us; the stored air
	// date is what already answered this question.
	if item.LastAirDate == nil || latestAiredDate <= *item.LastAirDate {
		return false
	}
	aired, err := time.Parse(time.DateOnly, latestAiredDate)
	if err != nil {
		return false
	}
	// Comparing against the completion instant treats "aired on the day it was
	// marked" as already covered.
	if item.CompletedAt != nil && !aired.After(*item.CompletedAt) {
		return false
	}
	watched := uint32(0)
	if item.Progress != nil {
		watched = *item.Progress
	}
	if watched > 1 {
		watched--
		item.Progress = &watched
	} else {
		item.Progress = nil
	}
	item.CompletedAt = nil
	return true
}

func isRoutineScanCandidate(item *MediaItem) bool {
	if !item.IsTV() {
		return false
	}
	if item.hasStatus(mediaStatusEnded) {
		return false
	}
	today := time.Now().UTC().Format(time.DateOnly)
	if item.NextReleaseDate != nil && *item.NextReleaseDate > today && !wantsNextSeason(item) {
		return false
	}
	return true
}

// wantsNextSeason reads the per-show "track new seasons" opt-in, which keeps a
// show on the routine scan cadence so its premieres are noticed on time.
func wantsNextSeason(item *MediaItem) bool {
	return item.TrackNextSeason != nil && *item.TrackNextSeason
}

// True when AniList owns this anime's status and release dates; TVMaze cannot
// reliably represent later anime seasons or airing state.
func animeSeasonTracking(item MediaItem) bool {
	if !isAnimeTagged(item) {
		return false
	}
	return item.TrackNextSeason != nil || item.NextReleaseDate != nil ||
		item.NextReleaseUnit != nil || item.hasStatus(mediaStatusAiring)
}

// animeTag marks a title as anime in either the user's tags or the provider's
// genres.
const animeTag = "ANIME"

func isAnimeTagged(item MediaItem) bool {
	if strings.HasPrefix(item.ID, providerPrefixAniList) {
		return true
	}
	for _, list := range []*[]string{item.Tags, item.Genres} {
		if list == nil {
			continue
		}
		for _, tag := range *list {
			if strings.EqualFold(strings.TrimSpace(tag), animeTag) {
				return true
			}
		}
	}
	return false
}

func shouldCheckShowWithStamp(item *MediaItem, opts TriggerUpdatesPayload, intervalDays, fullScanIntervalDays int, stamp providerCheckStamp) bool {
	if !item.IsTV() {
		return false
	}
	if (item.IsIgnored != nil && *item.IsIgnored) || IsIgnored(item.ID) {
		if opts.Force == nil || !*opts.Force {
			return false
		}
	}
	if opts.Force != nil && *opts.Force {
		return true
	}

	if !stamp.ok {
		return true
	}
	lastChecked := stamp.checkedAt

	isEnded := item.hasStatus(mediaStatusEnded)
	if isEnded && opts.IncludeEnded != nil && *opts.IncludeEnded {
		return true
	}

	today := time.Now().UTC().Format(time.DateOnly)
	hasFuture := item.NextReleaseDate != nil && *item.NextReleaseDate > today
	if hasFuture && opts.IncludeFuture != nil && *opts.IncludeFuture {
		return true
	}

	targetInterval := fullScanIntervalDays
	if isRoutineScanCandidate(item) {
		targetInterval = intervalDays
	}

	cutoff := time.Now().UTC().AddDate(0, 0, -targetInterval)
	return !lastChecked.After(cutoff)
}

// batchUpdateSelection returns the tracked series count and the shows a scan
// with `opts` would refresh, least-recently-checked first. The preview endpoint
// and the scan share it so the desktop dialog's count cannot drift from the work
// the daemon actually does.
func batchUpdateSelection(opts TriggerUpdatesPayload) (int, []*MediaItem) {
	items := LoadItemsMetadata()
	intervalDays := GetUpdateIntervalDays()
	fullScanIntervalDays := GetFullScanIntervalDays()
	ids := make([]string, 0, len(items))
	tracked := 0
	for i := range items {
		ids = append(ids, items[i].ID)
		if items[i].IsTV() {
			tracked++
		}
	}
	checkedAt := loadProviderCheckTimes(getChecksCachePath(), ids)

	candidates := lo.FilterMap(items, func(_ MediaItem, i int) (*MediaItem, bool) {
		stamp := checkedAt[cleanID(items[i].ID)]
		return &items[i], shouldCheckShowWithStamp(&items[i], opts, intervalDays,
			fullScanIntervalDays, stamp)
	})

	sort.Slice(candidates, func(i, j int) bool {
		a := checkedAt[cleanID(candidates[i].ID)]
		b := checkedAt[cleanID(candidates[j].ID)]
		if !a.ok && b.ok {
			return true
		}
		if a.ok && !b.ok {
			return false
		}
		if a.ok && b.ok && !a.checkedAt.Equal(b.checkedAt) {
			return a.checkedAt.Before(b.checkedAt)
		}
		return candidates[i].ID < candidates[j].ID
	})
	return tracked, candidates
}

func CheckAllShows(ctx context.Context, repoPath string, opts TriggerUpdatesPayload) int {
	updated, _ := CheckAllShowsReport(ctx, repoPath, opts)
	return updated
}

func CheckAllShowsReport(ctx context.Context, repoPath string, opts TriggerUpdatesPayload) (int, []error) {
	if !isCheckAllRunning.CompareAndSwap(false, true) {
		slog.Warn("Watchlist: TVMaze check already in progress, skipping concurrent run")
		return 0, nil
	}
	defer isCheckAllRunning.Store(false)

	_, candidates := batchUpdateSelection(opts)

	updatedCount := 0
	calendarNeedsSync := false
	var failures []error
	var seasonOwner func(MediaItem) bool
	if len(candidates) > 0 {
		seasonOwner = watchOrderOwnedSeasons(getBaseDir())
	}

	for _, cand := range candidates {
		if ctx.Err() != nil {
			slog.Debug("CheckAllShows cancelled")
			break
		}
		fresh := GetItem(cand.ID)
		if fresh == nil {
			continue
		}
		before := cloneMediaItem(*fresh)

		changed, completed, refreshErr := refreshShowTVMazeResultWithSeasonOwner(ctx, fresh, seasonOwner)
		if refreshErr != nil {
			failures = append(failures, fmt.Errorf("%s: %w", fresh.Title, refreshErr))
		}
		persisted := true
		if changed {
			persisted = updateItemTVMazeMetadataForJob(ctx, before, *fresh)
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
			RecordItemChecked(fresh.ID, time.Now().UTC())
		}
		if candidateDelay > 0 {
			omnitray.SleepContext(ctx, candidateDelay)
		}
	}

	if calendarNeedsSync {
		if err := SyncCalendar(ctx, repoPath, false); err != nil {
			if errors.Is(err, ErrCalendarPublishDeferred) {
				slog.Debug("Watchlist: calendar publish deferred until dotfiles sync completes")
			} else {
				slog.Error("Watchlist: calendar sync after TVMaze updates failed", "error", err)
				failures = append(failures, fmt.Errorf("calendar sync: %w", err))
			}
		}
	}

	return updatedCount, failures
}
