// Per-title locks and the fetch-if-missing/stale policy for related titles.

package related

import (
	"context"
	"fmt"
	"log/slog"
	"sync"
	"time"

	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray"
	catalogue "github.com/actions-bot-builder/dotfiles/watchlistd/catalogue"
	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	storage "github.com/actions-bot-builder/dotfiles/watchlistd/storage"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
)

// Space requests to respect Wikidata's rate limits.
var RelatedTitlesRequestSpacing = time.Second

// One lock per title: a dialog reading a sidecar must not wait behind another
// title's provider call, which takes as long as the Wikidata query.
var relatedTitlesLocks sync.Map

func RelatedTitleLock(id string) *core.WatchlistMutex {
	lock, _ := relatedTitlesLocks.LoadOrStore(id, &core.WatchlistMutex{})
	typedLock, ok := lock.(*core.WatchlistMutex)
	if !ok {
		panic("related title lock map contains an unexpected value")
	}
	return typedLock
}

type relatedTitlesFetcher func(ctx context.Context, item core.MediaItem) ([]watchlistapi.RelatedTitle, error)

func FetchRelatedTitleIfMissing(ctx context.Context, baseDir string, item core.MediaItem,
	fetch relatedTitlesFetcher,
) error {
	lock := RelatedTitleLock(item.ID)
	lock.Lock()
	defer lock.Unlock()
	if _, ok := LoadRelatedTitles(baseDir, item.ID); ok {
		return nil
	}
	_, err := fetchAndSaveRelatedTitle(ctx, baseDir, item, fetch)
	return err
}

func fetchRelatedTitleIfStale(ctx context.Context, baseDir string, item core.MediaItem, force bool,
	fetch relatedTitlesFetcher,
) (bool, error) {
	lock := RelatedTitleLock(item.ID)
	lock.Lock()
	defer lock.Unlock()
	if !force {
		if cached, ok := LoadRelatedTitles(baseDir, item.ID); ok &&
			!RelatedTitlesAreStale(cached, time.Now().UTC()) {
			return false, nil
		}
	}
	return fetchAndSaveRelatedTitle(ctx, baseDir, item, fetch)
}

func fetchAndSaveRelatedTitle(ctx context.Context, baseDir string, item core.MediaItem,
	fetch relatedTitlesFetcher,
) (bool, error) {
	if fetch == nil {
		return false, fmt.Errorf("related titles fetcher is not configured")
	}
	related, err := fetch(ctx, item)
	if err != nil {
		return false, err
	}
	FillReleaseDates(ctx, related, time.Now().UTC())
	if err := SaveRelatedTitles(baseDir, item.ID, related, time.Now().UTC()); err != nil {
		return false, err
	}
	return true, nil
}

// fillReleaseDates spends OMDb only on undated titles that may still be news.
func FillReleaseDates(ctx context.Context, related []watchlistapi.RelatedTitle, now time.Time) {
	for index := range related {
		title := &related[index]
		if title.ReleaseDate != nil && *title.ReleaseDate != "" {
			continue
		}
		if title.Year == nil || *title.Year < now.Year() ||
			!catalogue.RelatedTitlesImdbPattern.MatchString(title.Id) {
			continue
		}
		if ctx.Err() != nil {
			return
		}
		omdb, err := catalogue.LookupOMDbTitle(ctx, title.Id)
		if err != nil {
			slog.Debug("Watchlist: release date lookup failed", "id", title.Id, "error", err)
			continue
		}
		if date := omdb.ReleaseDate(); date != "" {
			title.ReleaseDate = &date
		}
	}
}

// RefreshRelatedTitles fetches stale eligible titles, or all when forced.
func RefreshRelatedTitles(ctx context.Context, baseDir string, force bool,
	fetch relatedTitlesFetcher,
) (int, []error) {
	if fetch == nil {
		return 0, []error{fmt.Errorf("related titles fetcher is not configured")}
	}
	updated := 0
	var failures []error
	attempted := false

	for _, item := range storage.LoadItems() {
		if ctx.Err() != nil {
			break
		}
		if !RelatedTitlesEligible(item) {
			continue
		}
		if !force {
			if record, ok := LoadRelatedTitles(baseDir, item.ID); ok &&
				!RelatedTitlesAreStale(record, time.Now().UTC()) {
				continue
			}
		}
		if attempted && !omnitray.SleepContext(ctx, RelatedTitlesRequestSpacing) {
			break
		}
		attempted = true

		fetched, err := fetchRelatedTitleIfStale(ctx, baseDir, item, force, fetch)
		if err != nil {
			slog.Warn("Watchlist: related titles fetch failed", "title", item.Title, "error", err)
			failures = append(failures, fmt.Errorf("%s: %w", item.Title, err))
			continue
		}
		if fetched {
			updated++
		}
	}

	if updated > 0 {
		slog.Info("Watchlist: related titles refreshed", "updated", updated, "force", force)
	}
	return updated, failures
}
