// Resolves and remembers poster URLs for related-feed rows.

package related

import (
	"context"
	"log/slog"
	"sync"
	"time"

	catalogue "github.com/actions-bot-builder/dotfiles/watchlistd/catalogue"
	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
)

// One panel open answers with what the feed already knows plus a bounded batch
// of lookups: a backlog of unresolved artwork must not hold the request open.
const (
	relatedPosterLookupBudget  = 48
	relatedPosterLookupWorkers = 4
	relatedPosterLookupTimeout = 5 * time.Second
)

// relatedPosterResolver names the daemon's IMDb artwork lookup, so the feed
// logic stays testable without the provider.
type relatedPosterResolver func(ctx context.Context, imdbID, title string) (string, error)

// resolveRelatedFeedPosters copies the released rows, filling the poster URLs
// the feed was missing. A tracked title shared by a whole franchise is looked
// up once, and a row that cannot be resolved stays empty for the next open.
func ResolveRelatedFeedPosters(ctx context.Context, items []watchlistapi.RelatedItem,
	resolve relatedPosterResolver,
) []watchlistapi.RelatedItem {
	if resolve == nil || len(items) == 0 {
		return items
	}

	pending := make([]string, 0, relatedPosterLookupBudget)
	queued := make(map[string]bool, relatedPosterLookupBudget)
	missing := func(id string, current *string) bool {
		if id == "" || (current != nil && *current != "") || queued[id] {
			return false
		}
		// Only IMDb titles have artwork the daemon can resolve.
		return catalogue.RelatedTitlesImdbPattern.MatchString(id)
	}
	for _, item := range items {
		for _, id := range []struct {
			value  string
			poster *string
		}{{item.SourceId, item.SourcePosterUrl}, {item.Id, item.PosterUrl}} {
			if len(pending) < relatedPosterLookupBudget && missing(id.value, id.poster) {
				queued[id.value] = true
				pending = append(pending, id.value)
			}
		}
	}
	if len(pending) == 0 {
		return items
	}

	lookupCtx, cancel := context.WithTimeout(ctx, relatedPosterLookupTimeout)
	defer cancel()

	resolved := make(map[string]string, len(pending))
	var resolvedMu core.WatchlistMutex
	var workers sync.WaitGroup
	work := make(chan string)
	for range relatedPosterLookupWorkers {
		workers.Add(1)
		go func() {
			defer workers.Done()
			for id := range work {
				url, err := resolve(lookupCtx, id, "")
				if err != nil {
					slog.Debug("Watchlist: related poster lookup failed", "id", id, "error", err)
					continue
				}
				if url == "" {
					continue
				}
				resolvedMu.Lock()
				resolved[id] = url
				resolvedMu.Unlock()
			}
		}()
	}
	for _, id := range pending {
		work <- id
	}
	close(work)
	workers.Wait()

	if len(resolved) == 0 {
		return items
	}
	filled := make([]watchlistapi.RelatedItem, len(items))
	copy(filled, items)
	for index := range filled {
		if url, ok := resolved[filled[index].SourceId]; ok {
			filled[index].SourcePosterUrl = &url
		}
		if url, ok := resolved[filled[index].Id]; ok {
			filled[index].PosterUrl = &url
		}
	}
	return filled
}

// rememberRelatedFeedPosters stores the URLs a panel answer resolved, so the
// next open spends no lookup on them. Failures are not remembered, which keeps
// a title whose artwork appears later retryable.
func RememberRelatedFeedPosters(items []watchlistapi.RelatedItem) {
	answers := make(map[string]watchlistapi.RelatedItem, len(items))
	for _, item := range items {
		answers[relatedFeedKey(item.SourceId, item.Id)] = item
	}

	relatedFeedMu.Lock()
	defer relatedFeedMu.Unlock()
	feed := LoadRelatedFeed()
	changed := false
	for index, entry := range feed.Entries {
		answer, ok := answers[relatedFeedKey(entry.SourceID, entry.ID)]
		if !ok {
			continue
		}
		if url := answer.SourcePosterUrl; url != nil && *url != "" &&
			(entry.SourcePosterURL == nil || *entry.SourcePosterURL != *url) {
			entry.SourcePosterURL = core.ClonePointer(url)
			changed = true
		}
		if url := answer.PosterUrl; url != nil && *url != "" &&
			(entry.PosterURL == nil || *entry.PosterURL != *url) {
			entry.PosterURL = core.ClonePointer(url)
			changed = true
		}
		feed.Entries[index] = entry
	}
	if !changed {
		return
	}
	if err := saveRelatedFeed(feed); err != nil {
		slog.Warn("Watchlist: failed to save related feed", "error", err)
	}
}
