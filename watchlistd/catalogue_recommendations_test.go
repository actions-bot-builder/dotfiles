package watchlist

import (
	"testing"

	catalogue "github.com/actions-bot-builder/dotfiles/watchlistd/catalogue"
	watchorder "github.com/actions-bot-builder/dotfiles/watchlistd/watchorder"
	"github.com/stretchr/testify/require"
)

func TestRecommendationLookupMatchesWatchlistItemAndWatchOrderRows(t *testing.T) {
	lookup := catalogue.RecommendationLookup{
		Items: []catalogue.RecommendationTargetItem{
			{Id: "tt_anime_recs", Title: "Example Series F"},
		},
		WatchOrders: []catalogue.RecommendationWatchOrderEntry{
			{
				WatchlistID: "tt_show",
				Entry: watchorder.WatchOrderStoredEntry{
					ID:           501,
					IDMal:        47864,
					TitleRomaji:  "Example Series F",
					TitleEnglish: "Example Series F",
				},
			},
			{
				WatchlistID: "tt_ignored",
				Ignored:     true,
				Entry: watchorder.WatchOrderStoredEntry{
					ID:           777,
					TitleEnglish: "Ignored Season",
				},
			},
		},
	}

	byTitle := watchorder.AniListRecommendation{ID: 154587, IDMal: 47864, TitleRomaji: "Example Series F",
		TitleEnglish: "Example Series F"}
	inWatchlist, target := lookup.Resolve(byTitle)
	require.True(t, inWatchlist)
	require.Equal(t, "https://www.imdb.com/title/tt_anime_recs/", target)

	byWatchOrder := watchorder.AniListRecommendation{ID: 501, TitleEnglish: "Tracked Show 2nd Season"}
	inWatchlist, target = lookup.Resolve(byWatchOrder)
	require.True(t, inWatchlist)
	require.Equal(t, "https://www.imdb.com/title/tt_show/", target)

	ignored := watchorder.AniListRecommendation{ID: 777, TitleEnglish: "Ignored Season"}
	inWatchlist, target = lookup.Resolve(ignored)
	require.False(t, inWatchlist)
	require.Empty(t, target)

	malOnly := watchorder.AniListRecommendation{IDMal: 12345, SiteURL: "https://anilist.co/anime/99999"}
	inWatchlist, target = lookup.Resolve(malOnly)
	require.False(t, inWatchlist)
	require.Equal(t, "https://myanimelist.net/anime/12345", target)

	aniListOnly := watchorder.AniListRecommendation{SiteURL: "https://anilist.co/anime/54321"}
	inWatchlist, target = lookup.Resolve(aniListOnly)
	require.False(t, inWatchlist)
	require.Equal(t, "https://anilist.co/anime/54321", target)
}

func TestRecommendationLookupLinksWatchOrderRowToItsWatchlistItem(t *testing.T) {
	lookup := catalogue.RecommendationLookup{
		Items: []catalogue.RecommendationTargetItem{{Id: "tt_show", Title: "Tracked Show"}},
		WatchOrders: []catalogue.RecommendationWatchOrderEntry{
			{
				WatchlistID: "tt_show",
				Entry: watchorder.WatchOrderStoredEntry{
					ID:                501,
					TitleEnglish:      "Tracked Show Season 2",
					LinkedWatchlistID: "tt_linked",
				},
			},
		},
	}

	inWatchlist, target := lookup.Resolve(watchorder.AniListRecommendation{ID: 501})
	require.True(t, inWatchlist)
	require.Equal(t, "https://www.imdb.com/title/tt_linked/", target)
}
