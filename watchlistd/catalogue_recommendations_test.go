package watchlist

import (
	"testing"

	"github.com/stretchr/testify/require"
)

func TestRecommendationLookupMatchesWatchlistItemAndWatchOrderRows(t *testing.T) {
	lookup := recommendationLookup{
		items: []recommendationTargetItem{
			{id: "tt_anime_recs", title: "Example Series F"},
		},
		watchOrders: []recommendationWatchOrderEntry{
			{
				watchlistID: "tt_show",
				entry: WatchOrderStoredEntry{
					ID:           501,
					IDMal:        47864,
					TitleRomaji:  "Example Series F",
					TitleEnglish: "Example Series F",
				},
			},
			{
				watchlistID: "tt_ignored",
				ignored:     true,
				entry: WatchOrderStoredEntry{
					ID:           777,
					TitleEnglish: "Ignored Season",
				},
			},
		},
	}

	byTitle := AniListRecommendation{ID: 154587, IDMal: 47864, TitleRomaji: "Example Series F",
		TitleEnglish: "Example Series F"}
	inWatchlist, target := lookup.resolve(byTitle)
	require.True(t, inWatchlist)
	require.Equal(t, "https://www.imdb.com/title/tt_anime_recs/", target)

	byWatchOrder := AniListRecommendation{ID: 501, TitleEnglish: "Tracked Show 2nd Season"}
	inWatchlist, target = lookup.resolve(byWatchOrder)
	require.True(t, inWatchlist)
	require.Equal(t, "https://www.imdb.com/title/tt_show/", target)

	ignored := AniListRecommendation{ID: 777, TitleEnglish: "Ignored Season"}
	inWatchlist, target = lookup.resolve(ignored)
	require.False(t, inWatchlist)
	require.Empty(t, target)

	malOnly := AniListRecommendation{IDMal: 12345, SiteURL: "https://anilist.co/anime/99999"}
	inWatchlist, target = lookup.resolve(malOnly)
	require.False(t, inWatchlist)
	require.Equal(t, "https://myanimelist.net/anime/12345", target)

	aniListOnly := AniListRecommendation{SiteURL: "https://anilist.co/anime/54321"}
	inWatchlist, target = lookup.resolve(aniListOnly)
	require.False(t, inWatchlist)
	require.Equal(t, "https://anilist.co/anime/54321", target)
}

func TestRecommendationLookupLinksWatchOrderRowToItsWatchlistItem(t *testing.T) {
	lookup := recommendationLookup{
		items: []recommendationTargetItem{{id: "tt_show", title: "Tracked Show"}},
		watchOrders: []recommendationWatchOrderEntry{
			{
				watchlistID: "tt_show",
				entry: WatchOrderStoredEntry{
					ID:                501,
					TitleEnglish:      "Tracked Show Season 2",
					LinkedWatchlistID: "tt_linked",
				},
			},
		},
	}

	inWatchlist, target := lookup.resolve(AniListRecommendation{ID: 501})
	require.True(t, inWatchlist)
	require.Equal(t, "https://www.imdb.com/title/tt_linked/", target)
}
