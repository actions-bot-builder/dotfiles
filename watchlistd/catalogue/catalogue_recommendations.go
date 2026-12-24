// Recommendation lookup helpers matching watchlist and watch-order entries.

package catalogue

import (
	"context"
	"strconv"
	"strings"

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	watchorder "github.com/actions-bot-builder/dotfiles/watchlistd/watchorder"
)

type RecommendationTargetItem struct {
	Id    string
	Title string
}

type RecommendationWatchOrderEntry struct {
	WatchlistID string
	Entry       watchorder.WatchOrderStoredEntry
	Ignored     bool
}

type RecommendationLookup struct {
	Items       []RecommendationTargetItem
	WatchOrders []RecommendationWatchOrderEntry
}

func LoadRecommendationLookup(ctx context.Context) RecommendationLookup {
	var lookup RecommendationLookup
	if store := core.CurrentEventStore(); store != nil {
		_ = store.ViewState(ctx, func(state core.WatchlistState, _ string) {
			for _, item := range state.Items {
				lookup.Items = append(lookup.Items, RecommendationTargetItem{Id: item.ID, Title: item.Title})
			}
		})
	}
	orders, err := watchorder.LoadWatchOrders(core.GetBaseDir()) //nolint:contextcheck // local watch-order file reads have no cancellation.
	if err == nil {
		for _, record := range orders {
			for _, entry := range record.Items {
				lookup.WatchOrders = append(lookup.WatchOrders, RecommendationWatchOrderEntry{
					WatchlistID: record.WatchlistID,
					Entry:       entry,
					Ignored:     watchorder.WatchOrderEntryIgnored(record, entry),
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

func titleMatchesRecommendation(title string, rec watchorder.AniListRecommendation) bool {
	title = strings.TrimSpace(title)
	if title == "" {
		return false
	}
	for _, candidate := range []string{rec.TitleRomaji, rec.TitleEnglish} {
		candidate = strings.TrimSpace(candidate)
		if candidate == "" {
			continue
		}
		if core.NameMatchesTitle(title, candidate) ||
			strings.Contains(strings.ToLower(title), strings.ToLower(candidate)) {
			return true
		}
	}
	return false
}

func (lookup RecommendationLookup) matchingItem(rec watchorder.AniListRecommendation) (RecommendationTargetItem, bool) {
	for _, item := range lookup.Items {
		if titleMatchesRecommendation(item.Title, rec) {
			return item, true
		}
	}
	return RecommendationTargetItem{}, false
}

func (lookup RecommendationLookup) matchingEntry(rec watchorder.AniListRecommendation) (RecommendationWatchOrderEntry, bool) {
	for _, row := range lookup.WatchOrders {
		if row.Ignored {
			continue
		}
		if rec.ID > 0 && uint64(row.Entry.ID) == rec.ID {
			return row, true
		}
		if rec.IDMal > 0 && uint64(row.Entry.IDMal) == rec.IDMal {
			return row, true
		}
		if titleMatchesRecommendation(row.Entry.TitleRomaji, rec) ||
			titleMatchesRecommendation(row.Entry.TitleEnglish, rec) {
			return row, true
		}
	}
	return RecommendationWatchOrderEntry{}, false
}

func (lookup RecommendationLookup) Resolve(rec watchorder.AniListRecommendation) (bool, string) {
	if item, ok := lookup.matchingItem(rec); ok {
		return true, providerURLForID(item.Id)
	}
	if row, ok := lookup.matchingEntry(rec); ok {
		targetID := row.Entry.LinkedWatchlistID
		if targetID == "" {
			targetID = row.WatchlistID
		}
		if url := providerURLForID(targetID); url != "" {
			return true, url
		}
		return true, fallbackRecommendationURL(rec)
	}
	return false, fallbackRecommendationURL(rec)
}

func fallbackRecommendationURL(rec watchorder.AniListRecommendation) string {
	if rec.IDMal > 0 {
		return "https://myanimelist.net/anime/" + strconv.FormatUint(rec.IDMal, 10)
	}
	return rec.SiteURL
}
