// Recommendation lookup helpers matching watchlist and watch-order entries.

package watchlist

import (
	"context"
	"strconv"
	"strings"
)

type recommendationTargetItem struct {
	id    string
	title string
}

type recommendationWatchOrderEntry struct {
	watchlistID string
	entry       WatchOrderStoredEntry
	ignored     bool
}

type recommendationLookup struct {
	items       []recommendationTargetItem
	watchOrders []recommendationWatchOrderEntry
}

func loadRecommendationLookup(ctx context.Context) recommendationLookup {
	var lookup recommendationLookup
	if store := currentEventStore(); store != nil {
		_ = store.ViewState(ctx, func(state WatchlistState, _ string) {
			for _, item := range state.Items {
				lookup.items = append(lookup.items, recommendationTargetItem{id: item.ID, title: item.Title})
			}
		})
	}
	orders, err := LoadWatchOrders(getBaseDir()) //nolint:contextcheck // local watch-order file reads have no cancellation.
	if err == nil {
		for _, record := range orders {
			for _, entry := range record.Items {
				lookup.watchOrders = append(lookup.watchOrders, recommendationWatchOrderEntry{
					watchlistID: record.WatchlistID,
					entry:       entry,
					ignored:     watchOrderEntryIgnored(record, entry),
				})
			}
		}
	}
	return lookup
}

func providerURLForID(id string) string {
	id = strings.TrimSpace(id)
	switch {
	case strings.HasPrefix(id, "tt"):
		return "https://www.imdb.com/title/" + id + "/"
	case strings.HasPrefix(id, "ol:"):
		return "https://openlibrary.org/works/" + strings.TrimPrefix(id, "ol:")
	case strings.HasPrefix(id, "igdb:"):
		return "https://www.igdb.com/games/" + strings.TrimPrefix(id, "igdb:")
	case strings.HasPrefix(id, "al:manga:"), strings.HasPrefix(id, "al:novel:"):
		return "https://anilist.co/manga/" + id[len("al:manga:"):]
	}
	return ""
}

func titleMatchesRecommendation(title string, rec AniListRecommendation) bool {
	title = strings.TrimSpace(title)
	if title == "" {
		return false
	}
	for _, candidate := range []string{rec.TitleRomaji, rec.TitleEnglish} {
		candidate = strings.TrimSpace(candidate)
		if candidate == "" {
			continue
		}
		if nameMatchesTitle(title, candidate) ||
			strings.Contains(strings.ToLower(title), strings.ToLower(candidate)) {
			return true
		}
	}
	return false
}

func (lookup recommendationLookup) matchingItem(rec AniListRecommendation) (recommendationTargetItem, bool) {
	for _, item := range lookup.items {
		if titleMatchesRecommendation(item.title, rec) {
			return item, true
		}
	}
	return recommendationTargetItem{}, false
}

func (lookup recommendationLookup) matchingEntry(rec AniListRecommendation) (recommendationWatchOrderEntry, bool) {
	for _, row := range lookup.watchOrders {
		if row.ignored {
			continue
		}
		if rec.ID > 0 && uint64(row.entry.ID) == rec.ID {
			return row, true
		}
		if rec.IDMal > 0 && uint64(row.entry.IDMal) == rec.IDMal {
			return row, true
		}
		if titleMatchesRecommendation(row.entry.TitleRomaji, rec) ||
			titleMatchesRecommendation(row.entry.TitleEnglish, rec) {
			return row, true
		}
	}
	return recommendationWatchOrderEntry{}, false
}

func (lookup recommendationLookup) resolve(rec AniListRecommendation) (bool, string) {
	if item, ok := lookup.matchingItem(rec); ok {
		return true, providerURLForID(item.id)
	}
	if row, ok := lookup.matchingEntry(rec); ok {
		targetID := row.entry.LinkedWatchlistID
		if targetID == "" {
			targetID = row.watchlistID
		}
		if url := providerURLForID(targetID); url != "" {
			return true, url
		}
		return true, fallbackRecommendationURL(rec)
	}
	return false, fallbackRecommendationURL(rec)
}

func fallbackRecommendationURL(rec AniListRecommendation) string {
	if rec.IDMal > 0 {
		return "https://myanimelist.net/anime/" + strconv.FormatUint(rec.IDMal, 10)
	}
	return rec.SiteURL
}
