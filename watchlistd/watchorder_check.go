// Periodic AniList checks that keep stored watch orders current.

package watchlist

import (
	"context"
	"errors"
	"fmt"
	"log/slog"
	"strings"
	"sync/atomic"
	"time"
)

var isAnimeWatchOrderCheckRunning atomic.Bool

func CheckAllAnimeWatchOrders(ctx context.Context, baseDir string, force bool) int {
	updated, _ := CheckAllAnimeWatchOrdersReport(ctx, baseDir, force)
	return updated
}

func CheckAllAnimeWatchOrdersReport(ctx context.Context, baseDir string, force bool) (int, []string) {
	updated, errs := CheckAllAnimeWatchOrdersReportErrors(ctx, baseDir, force)
	if len(errs) == 0 {
		return updated, nil
	}
	failures := make([]string, 0, len(errs))
	for _, err := range errs {
		failures = append(failures, err.Error())
	}
	return updated, failures
}

// Keeps failure causes for the health tracker, which ignores benign ones.
func loadIgnoredAnilistShows(baseDir string) map[string]bool {
	cfg, ok := readMymediaConfigIfPresent(baseDir)
	if !ok {
		return nil
	}
	res := make(map[string]bool, len(cfg.IgnoredAniListShows)*2)
	for _, s := range cfg.IgnoredAniListShows {
		s = cleanID(s)
		if s != "" {
			res[s] = true
		}
	}
	return res
}

func CheckAllAnimeWatchOrdersReportErrors(ctx context.Context, baseDir string, force bool) (int, []error) {
	if !isAnimeWatchOrderCheckRunning.CompareAndSwap(false, true) {
		slog.Debug("Watchlist: anime watch-order check already running, skipping")
		return 0, nil
	}
	defer isAnimeWatchOrderCheckRunning.Store(false)
	if strings.TrimSpace(baseDir) == "" {
		baseDir = getBaseDir()
	}

	orders, err := LoadWatchOrders(baseDir)
	if err != nil {
		slog.Error("Watchlist: failed to load watch orders for periodic check", "error", err)
		return 0, []error{fmt.Errorf("load watch orders: %w", err)}
	}

	ignoredShows := loadIgnoredAnilistShows(baseDir)
	animeItems := animeWatchOrderCandidates(loadAnimeWatchOrderScanItems(), orders, force)
	if len(animeItems) == 0 {
		return 0, nil
	}

	// One shared pacer spaces every AniList request; the run never sleeps here.
	batch := &animeCheckBatch{
		baseDir: baseDir,
		client:  NewAniListClient("", nil),
		orders:  orders,
		force:   force,
	}
	for index, item := range animeItems {
		if ctx.Err() != nil {
			break
		}
		ignored := ignoredShows[cleanID(item.ID)] ||
			ignoredShows[cleanID(item.Title)]
		if !force && ignored {
			continue
		}
		if batch.runItem(ctx, item, ignored, len(animeItems)-index) {
			break
		}
	}
	return batch.updated, batch.failures
}

// animeWatchOrderCandidates is the set the sweep may check: films and shows that
// are not deleted, not ignored unless forced, and anime by tag, id or an
// existing watch-order record.
func animeWatchOrderCandidates(items []MediaItem, orders map[string]WatchOrderRecord, force bool) []MediaItem {
	var candidates []MediaItem
	for _, item := range items {
		if !item.IsMovie() && !item.IsTV() {
			continue
		}
		if item.IsDeleted != nil && *item.IsDeleted {
			continue
		}
		if !force && ((item.IsIgnored != nil && *item.IsIgnored) || IsIgnored(item.ID)) {
			continue
		}
		if isAnimeItem(item, orders) {
			candidates = append(candidates, item)
		}
	}
	return candidates
}

// animeCheckBatch is one sweep's shared state: the orders map it merges into, the
// pacer-owning client, and the count and failures the caller reports.
// runItem returns stop when AniList rate-limits the sweep.
type animeCheckBatch struct {
	baseDir  string
	client   *AniListClient
	orders   map[string]WatchOrderRecord
	force    bool
	updated  int
	failures []error
}

func (batch *animeCheckBatch) runItem(ctx context.Context, item MediaItem, ignored bool, remaining int) (stop bool) {
	// Unmatched titles have no record to carry a check stamp. Skip them before
	// loading the full event-backed item, which includes fields this batch scan
	// deliberately excludes from its lightweight projection.
	if !batch.force {
		if missingAt, seen := GetAnimeMissingChecked(item.ID); seen &&
			time.Since(missingAt) < AnimeWatchOrderCheckInterval {
			return false
		}
	}

	freshItem := GetItem(item.ID)
	if freshItem == nil {
		return false
	}

	updated, hasNewMain, err := checkAnimeWatchOrder(ctx, batch.baseDir, batch.client, freshItem, batch.force, batch.orders)
	switch {
	case errors.Is(err, ErrAniListRateLimited):
		return batch.rateLimited("anime check", remaining)
	case err != nil:
		// Only the graph lookup can report a title as missing, so only it owns
		// the missing-title stamp: an unmatched title is retried on a later pass.
		if errors.Is(err, errAniListTitleMissing) {
			RecordAnimeMissingChecked(item.ID, time.Now().UTC())
		} else {
			ClearAnimeMissingChecked(item.ID)
		}
		batch.recordFailure("anime watch order check", freshItem.Title, err, ignored)
		return false
	}
	ClearAnimeMissingChecked(item.ID)
	if updated {
		batch.updated++
		if hasNewMain {
			slog.Info("Watchlist: Anime marked as priority 1 with new main storyline entry",
				"title", freshItem.Title, "next_release", freshItem.NextReleaseDate)
		}
	}

	episodesUpdated, episodeErr := checkLatestSeasonEpisodes(ctx, batch.baseDir, batch.client, freshItem, batch.orders)
	switch {
	case errors.Is(episodeErr, ErrAniListRateLimited):
		return batch.rateLimited("episode check", remaining)
	case episodeErr != nil:
		batch.recordFailure("AniList episode check", freshItem.Title, episodeErr, ignored)
		return false
	case episodesUpdated:
		batch.updated++
	}
	return false
}

// rateLimited stops the sweep: retrying the remaining titles would only collect
// more 429s, and their check stamps are untouched, so the next pass resumes.
func (batch *animeCheckBatch) rateLimited(phase string, remaining int) bool {
	slog.Warn("Watchlist: stopping the "+phase+", AniList rate limit reached", "remaining", remaining)
	batch.failures = append(batch.failures, fmt.Errorf(
		"%w: the remaining titles are checked on the next pass", ErrAniListRateLimited))
	return true
}

func (batch *animeCheckBatch) recordFailure(phase, title string, err error, ignored bool) {
	if ignored {
		slog.Debug("Watchlist: ignoring anilist error for show", "title", title, "error", err)
		return
	}
	slog.Warn("Watchlist: "+phase+" failed", "title", title, "error", err)
	batch.failures = append(batch.failures, fmt.Errorf("%s: %w", title, err))
}
