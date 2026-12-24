// Released related items: rows whose artwork and metadata are ready to show.

package related

import (
	"log/slog"
	"slices"
	"strings"
	"time"

	catalogue "github.com/actions-bot-builder/dotfiles/watchlistd/catalogue"
	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	watchlistpkg "github.com/actions-bot-builder/dotfiles/watchlistd/watchlist"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
	"github.com/samber/lo"
)

// releasedRelatedItems lists recent releases newest first. Admitting a relation
// is permanent, so a title that was news when first seen keeps its row.
func ReleasedRelatedItems(baseDir string, items []core.MediaItem, now time.Time) []watchlistapi.RelatedItem {
	hidden, err := watchlistpkg.LoadHiddenRelated()
	if err != nil {
		// An unreadable hide list must not empty the feed; the rows come back
		// once the file can be read again.
		slog.Warn("Watchlist: failed to read hidden related titles", "error", err)
	}
	relatedFeedMu.Lock()
	defer relatedFeedMu.Unlock()

	today := dateOnly(now)
	cutoff := today.AddDate(0, -relatedFeedWindowMonths, 0)
	feed := LoadRelatedFeed()
	index := relatedFeedIndex(feed)
	if refreshRelatedFeed(&feed, index, baseDir, items, today, cutoff) {
		if err := saveRelatedFeed(feed); err != nil {
			slog.Warn("Watchlist: failed to save related feed", "error", err)
		}
	}
	return visibleRelatedFeed(feed, hidden)
}

// relatedFeedIndex maps every stored row's key to its position, which is how a
// refresh tells a new release from one the feed already lists.
func relatedFeedIndex(feed relatedFeedRecord) map[string]int {
	index := make(map[string]int, len(feed.Entries))
	for position, entry := range feed.Entries {
		index[relatedFeedKey(entry.SourceID, entry.ID)] = position
	}
	return index
}

// refreshRelatedFeed adds the releases the sidecars now list and reports whether
// the feed changed.
func refreshRelatedFeed(feed *relatedFeedRecord, index map[string]int, baseDir string,
	items []core.MediaItem, today, cutoff time.Time) bool {
	changed := false
	for _, item := range items {
		if !RelatedTitlesEligible(item) {
			continue
		}
		record, ok := LoadRelatedTitles(baseDir, item.ID)
		if !ok {
			continue
		}
		for _, title := range record.Related {
			entry, ok := relatedFeedEntryFor(item, title, index, today, cutoff)
			if !ok {
				continue
			}
			key := relatedFeedKey(entry.SourceID, entry.ID)
			if position, listed := index[key]; listed {
				// A later sidecar refresh can fill in the poster or exact day.
				if !sameRelatedFeedEntry(feed.Entries[position], entry) {
					feed.Entries[position] = entry
					changed = true
				}
				continue
			}
			feed.Entries = append(feed.Entries, entry)
			index[key] = len(feed.Entries) - 1
			changed = true
		}
	}
	return changed
}

// relatedFeedEntryFor admits a title once it has been released, and keeps a row
// the feed already carries so its poster and exact day can be refreshed.
func relatedFeedEntryFor(item core.MediaItem, title watchlistapi.RelatedTitle, index map[string]int,
	today, cutoff time.Time) (relatedFeedEntry, bool) {
	recent, released := relatedTitleFreshness(title, today, cutoff)
	if !released {
		return relatedFeedEntry{}, false
	}
	if _, listed := index[relatedFeedKey(item.ID, title.Id)]; !recent && !listed {
		return relatedFeedEntry{}, false
	}
	releaseDate := relatedFeedReleaseDate(title)
	if releaseDate == "" {
		return relatedFeedEntry{}, false
	}
	var entryType *catalogue.ImdbResultKind
	if title.Type != nil {
		entryType = lo.ToPtr(catalogue.ImdbResultKind(*title.Type))
	}
	return relatedFeedEntry{
		SourceID:    item.ID,
		SourceTitle: item.Title,
		ID:          title.Id,
		Title:       title.Title,
		Relation:    catalogue.WikidataRelation(title.Relation),
		Type:        entryType,
		PosterURL:   core.ClonePointer(title.PosterUrl),
		ReleaseDate: releaseDate,
	}, true
}

// visibleRelatedFeed drops what the user hid and lists newest first.
func visibleRelatedFeed(feed relatedFeedRecord, hidden map[string]struct{}) []watchlistapi.RelatedItem {
	released := make([]watchlistapi.RelatedItem, 0, len(feed.Entries))
	for _, entry := range feed.Entries {
		if _, isHidden := hidden[entry.ID]; isHidden {
			continue
		}
		released = append(released, relatedFeedItem(entry))
	}
	slices.SortStableFunc(released, compareRelatedItems)
	return released
}

func compareRelatedItems(left, right watchlistapi.RelatedItem) int {
	leftKey, rightKey := relatedFeedSortKey(left.ReleaseDate), relatedFeedSortKey(right.ReleaseDate)
	if leftKey != rightKey {
		return strings.Compare(rightKey, leftKey)
	}
	if order := strings.Compare(strings.ToLower(left.Title), strings.ToLower(right.Title)); order != 0 {
		return order
	}
	if order := strings.Compare(strings.ToLower(left.SourceTitle), strings.ToLower(right.SourceTitle)); order != 0 {
		return order
	}
	return strings.Compare(left.SourceId+"|"+left.Id, right.SourceId+"|"+right.Id)
}

// parseReleaseDate rejects malformed days, which must not be shown at an
// arbitrary position in the list.
func parseReleaseDate(value *string) (time.Time, bool) {
	if value == nil {
		return time.Time{}, false
	}
	date, err := time.Parse(time.DateOnly, strings.TrimSpace(*value))
	if err != nil {
		return time.Time{}, false
	}
	return date, true
}

func dateOnly(now time.Time) time.Time {
	year, month, day := now.UTC().Date()
	return time.Date(year, month, day, 0, 0, 0, 0, time.UTC)
}
