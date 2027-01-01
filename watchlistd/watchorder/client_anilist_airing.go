// AniList airing schedule: id/title resolution, next-episode selection, cache.

package watchorder

import (
	"context"
	"fmt"
	"sort"
	"strings"
	"time"

	"github.com/actions-bot-builder/dotfiles/watchlistd/anilist"
	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
)

func FormatFuzzyDate(year, month, day int) string {
	if year <= 0 {
		return ""
	}
	if month <= 1 && day <= 1 {
		return fmt.Sprintf("%04d-12-31", year)
	}
	return fmt.Sprintf("%04d-%02d-%02d", year, month, max(day, 1))
}

var formatFuzzyDate = FormatFuzzyDate

// AniListAiringSchedule includes upcoming episodes and the newest aired one.
// Episodes is zero when AniList has not announced a total, not when none exist.
type AniListAiringSchedule struct {
	ID       uint64                 `json:"id"`
	IDMal    uint64                 `json:"id_mal,omitempty"`
	SiteURL  string                 `json:"site_url,omitempty"`
	Title    string                 `json:"title"`
	Status   anilist.MediaStatus    `json:"status,omitempty"`
	Format   anilist.MediaFormat    `json:"format,omitempty"`
	Episodes int                    `json:"episodes,omitempty"`
	Next     *AniListAiringEpisode  `json:"next,omitempty"`
	Upcoming []AniListAiringEpisode `json:"upcoming,omitempty"`
	// LastAired is the newest episode AniList says has aired, with its exact air
	// date. A season check uses it to tell whether anything arrived since the
	// title was last looked at.
	LastAired *AniListAiringEpisode `json:"last_aired,omitempty"`
}

const (
	anilistAiringPageSize = 50
	anilistAiringCacheTTL = 6 * time.Hour
	// Bounds the map for a daemon that runs for weeks.
	anilistAiringCacheMaxEntries = 512
)

// FetchAiringSchedule resolves by id or title; an unknown title yields (nil, nil).
// Title -> id lookups and schedules, including negative answers, are cached for
// a few hours; concurrent lookups for the same anime share one provider call.
func (c *AniListClient) FetchAiringSchedule(ctx context.Context, anilistID uint64, title string) (*AniListAiringSchedule, error) {
	if anilistID == 0 {
		searchTitle := strings.TrimSpace(title)
		if searchTitle == "" {
			return nil, fmt.Errorf("anilist id and title are both empty")
		}
		resolved, err := c.ResolveAnimeByTitle(ctx, searchTitle)
		if err != nil {
			return nil, err
		}
		if resolved == nil {
			// Better no schedule than another show's schedule.
			return nil, nil
		}
		anilistID = resolved.ID
	}

	key := airingCacheKey(anilistID, "")
	if schedule, ok := c.cachedAiringSchedule(key); ok {
		return schedule, nil
	}
	return c.scheduleLookups.Do(ctx, key, func() (*AniListAiringSchedule, error) {
		if schedule, ok := c.cachedAiringSchedule(key); ok {
			return schedule, nil
		}
		schedule, err := c.fetchAiringSchedule(ctx, anilistID, "")
		if err != nil {
			return nil, err
		}
		c.storeAiringSchedule(key, schedule)
		return schedule, nil
	})
}

func airingCacheKey(anilistID uint64, title string) string {
	if anilistID > 0 {
		return fmt.Sprintf("id:%d", anilistID)
	}
	return "title:" + core.CleanID(title)
}

func (c *AniListClient) cachedAiringSchedule(key string) (*AniListAiringSchedule, bool) {
	return c.airing.Get(key)
}

func (c *AniListClient) storeAiringSchedule(key string, schedule *AniListAiringSchedule) {
	c.airing.Put(key, schedule)
}

// cloneAiringSchedule keeps callers from mutating the cached answer.
func cloneAiringSchedule(schedule *AniListAiringSchedule) *AniListAiringSchedule {
	if schedule == nil {
		return nil
	}
	cloned := *schedule
	if schedule.Upcoming != nil {
		cloned.Upcoming = append([]AniListAiringEpisode(nil), schedule.Upcoming...)
	}
	if schedule.LastAired != nil {
		lastAired := *schedule.LastAired
		cloned.LastAired = &lastAired
	}
	if schedule.Next != nil {
		next := *schedule.Next
		cloned.Next = &next
	}
	return &cloned
}

func (c *AniListClient) fetchAiringSchedule(ctx context.Context, anilistID uint64, title string) (*AniListAiringSchedule, error) {
	id := anilistID
	if id == 0 {
		searchTitle := strings.TrimSpace(title)
		if searchTitle == "" {
			return nil, fmt.Errorf("anilist id and title are both empty")
		}
		resolved, err := c.ResolveAnimeByTitle(ctx, searchTitle)
		if err != nil {
			return nil, err
		}
		if resolved == nil {
			// Better no schedule than another show's schedule.
			return nil, nil
		}
		id = resolved.ID
	}

	fetchPage := func(page int) (*anilist.AnimeAiringScheduleResponse, error) {
		resp, err := anilist.AnimeAiringSchedule(ctx, c.client, int(id), anilistAiringPageSize, page)
		if err != nil {
			return nil, fmt.Errorf("anilist airing schedule for id %d: %w", id, err)
		}
		if resp == nil || resp.Media.Id == 0 {
			return nil, nil
		}
		return resp, nil
	}

	resp, err := fetchPage(1)
	if err != nil {
		return nil, err
	}
	if resp == nil {
		return nil, nil
	}
	media := resp.Media

	mediaTitle := media.Title.English
	if strings.TrimSpace(mediaTitle) == "" {
		mediaTitle = media.Title.Romaji
	}
	schedule := &AniListAiringSchedule{
		ID:       uint64(media.Id),
		IDMal:    uint64(media.IdMal),
		SiteURL:  media.SiteUrl,
		Title:    mediaTitle,
		Status:   media.Status,
		Format:   media.Format,
		Episodes: media.Episodes,
	}

	nodes := media.AiringSchedule.Nodes
	// A long-running show spans multiple pages, and only the last page holds
	// its newest episodes.
	if total := media.AiringSchedule.PageInfo.Total; total > anilistAiringPageSize {
		lastPage := (total + anilistAiringPageSize - 1) / anilistAiringPageSize
		lastResp, pageErr := fetchPage(lastPage)
		if pageErr != nil {
			return nil, pageErr
		}
		if lastResp != nil {
			nodes = append(nodes, lastResp.Media.AiringSchedule.Nodes...)
		}
	}

	now := time.Now().Unix()
	seen := make(map[int]bool, len(nodes))
	for _, node := range nodes {
		if node.Episode <= 0 || seen[node.Episode] {
			continue
		}
		seen[node.Episode] = true
		episode := AniListAiringEpisode{
			Episode:         node.Episode,
			AiringAt:        int64(node.AiringAt),
			TimeUntilAiring: int64(node.TimeUntilAiring),
		}
		if int64(node.AiringAt) <= now {
			if schedule.LastAired == nil || episode.Episode > schedule.LastAired.Episode {
				aired := episode
				schedule.LastAired = &aired
			}
			continue
		}
		schedule.Upcoming = append(schedule.Upcoming, episode)
	}
	sort.Slice(schedule.Upcoming, func(i, j int) bool {
		return schedule.Upcoming[i].Episode < schedule.Upcoming[j].Episode
	})

	if next := media.NextAiringEpisode; next.Episode > 0 {
		schedule.Next = &AniListAiringEpisode{
			Episode:         next.Episode,
			AiringAt:        int64(next.AiringAt),
			TimeUntilAiring: int64(next.TimeUntilAiring),
		}
	} else if len(schedule.Upcoming) > 0 {
		first := schedule.Upcoming[0]
		schedule.Next = &first
	}
	return schedule, nil
}
