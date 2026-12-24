// AniList average score for one anime media entry.

package watchorder

import (
	"context"
	"fmt"

	"github.com/actions-bot-builder/dotfiles/watchlistd/anilist"
)

// AniListRating is one season entry's score on the ten-point scale the rating
// badges use, with the number of list entries behind it.
type AniListRating struct {
	ID     uint64
	Rating float32
	Votes  int64
}

// FetchAnimeRating asks AniList for one media entry. The item ratings cache in
// item_ratings.go decides when to call it; a media with no score yet is a miss,
// not a zero.
func (c *AniListClient) FetchAnimeRating(ctx context.Context, anilistID uint64) (*AniListRating, error) {
	if anilistID == 0 {
		return nil, nil
	}
	resp, err := anilist.AnimeRating(ctx, c.client, int(anilistID))
	if err != nil {
		return nil, fmt.Errorf("anilist rating for id %d: %w", anilistID, err)
	}
	if resp == nil || resp.Media.Id == 0 || resp.Media.AverageScore <= 0 {
		return nil, nil
	}

	var votes int64
	for _, bucket := range resp.Media.Stats.ScoreDistribution {
		votes += int64(bucket.Amount)
	}
	return &AniListRating{
		ID:     uint64(resp.Media.Id),
		Rating: float32(resp.Media.AverageScore) / 10,
		Votes:  votes,
	}, nil
}
