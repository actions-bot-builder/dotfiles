// Applies TVMaze metadata and season counts to an item.

package catalogue

import (
	"context"
	"fmt"
	"log/slog"
	"net/http"
	"slices"
	"strings"
	"time"

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	storage "github.com/actions-bot-builder/dotfiles/watchlistd/storage"
	watchorder "github.com/actions-bot-builder/dotfiles/watchlistd/watchorder"
	"github.com/samber/lo"
)

func refreshShowTVMazeResultWithSeasonOwner(ctx context.Context, item *core.MediaItem,
	seasonOwner func(core.MediaItem) bool) (bool, bool, error) {
	if item == nil || !item.IsTV() {
		return false, true, nil
	}
	if seasonOwner == nil {
		seasonOwner = watchorder.WatchOrderOwnsSeasonCount
	}

	client := defaultTVMazeClient()
	tvmazeID, changed, finished, err := ensureTVMazeID(ctx, client, item)
	if err != nil {
		return false, false, err
	}
	if finished {
		return changed, true, nil
	}

	detailsPtr, code, err := client.GetShowDetails(ctx, tvmazeID)
	if err != nil {
		if code == http.StatusTooManyRequests {
			slog.Warn("TVMaze rate limit hit for details", "title", item.Title)
			TvmazeSleep(ctx, 5*time.Second)
			return false, false, fmt.Errorf("%w: rate limited on details", core.ErrProviderTransient)
		}
		slog.Warn("TVMaze details failed", "title", item.Title, "status", code, "error", err)
		return false, false, fmt.Errorf("details failed with status %d: %w", code, err)
	}
	details := *detailsPtr

	// TVMaze must not change a field the store will not keep. A usable watch order
	// owns the season layout, so the loader ignores those sidecar fields; an armed
	// anime owns its status and release dates on top of that. Writing them anyway
	// made the refresh report an update that vanished on the next reload.
	seasonOwned := seasonOwner(*item)
	watchOrderOwnsMetadata := seasonOwned || animeSeasonTracking(*item)
	changed = applyTVMazeMetadata(item, details, watchOrderOwnsMetadata) || changed

	timeline := buildTVMazeSeasonTimeline(*item, details, time.Now().UTC().Format(time.DateOnly))
	timeline.useEndedDateForLatestAired(*item, details)
	changed = applyTVMazeTimeline(item, timeline, seasonOwned, watchOrderOwnsMetadata) || changed

	now := time.Now().UTC()
	item.LastCheckedAt = &now
	return changed, true, nil
}

// ensureTVMazeID resolves the provider id once per item. finished reports the
// one answer that ends the refresh successfully: TVMaze has no such show.
func ensureTVMazeID(ctx context.Context, client *TVMazeClient, item *core.MediaItem) (uint64, bool, bool, error) {
	if item.TvmazeID != nil {
		return *item.TvmazeID, false, false, nil
	}
	data, code, err := client.LookupShow(ctx, item.ID)
	if err == nil {
		item.TvmazeID = &data.ID
		return data.ID, true, false, nil
	}
	switch code {
	case http.StatusNotFound:
		slog.Debug("Show not found on TVMaze", "imdb", item.ID)
		now := time.Now().UTC()
		item.LastCheckedAt = &now
		return 0, false, true, nil
	case http.StatusTooManyRequests:
		slog.Warn("TVMaze rate limit hit for lookup", "title", item.Title)
		TvmazeSleep(ctx, 5*time.Second)
		return 0, false, false, fmt.Errorf("%w: rate limited on lookup", core.ErrProviderTransient)
	}
	slog.Warn("TVMaze lookup failed", "imdb", item.ID, "status", code, "error", err)
	return 0, false, false, fmt.Errorf("lookup failed with status %d: %w", code, err)
}

func applyTVMazeMetadata(item *core.MediaItem, details core.TvmazeShow, watchOrderOwnsMetadata bool) bool {
	changed := false
	if !watchOrderOwnsMetadata &&
		(item.Status == nil || details.Status == nil || *item.Status != *details.Status) {
		if details.Status != nil {
			item.Status = details.Status
			changed = true
		}
	}
	if details.Summary != nil && strings.TrimSpace(*details.Summary) != "" {
		cleaned := core.CleanHTMLSummary(*details.Summary)
		if cleaned != "" && (item.Synopsis == nil || *item.Synopsis != cleaned) {
			item.Synopsis = &cleaned
			changed = true
		}
	}
	if len(details.Genres) > 0 {
		if item.Genres == nil || !slices.Equal(*item.Genres, details.Genres) {
			item.Genres = &details.Genres
			changed = true
		}
		// A genre the user deleted by hand stays deleted: the refresh sees the
		// override so it neither re-adds the tag nor reports a change for it.
		if merged := storage.MergeGenreTags(item.Tags, &details.Genres, core.GenreTagOverrides(item.ID)); !core.EqualTagSlices(item.Tags, merged) {
			item.Tags = merged
			changed = true
		}
	}
	return changed
}

// tvmazeSeasonTimeline is what a details answer says about seasons, read
// against the item's current position. Building it is a pure read; applying it
// is where the watch-order ownership rules decide what may be written.
type tvmazeSeasonTimeline struct {
	startedSeason     uint32
	startedDate       string
	latestAiredSeason uint32
	latestAiredDate   string
	upcomingSeason    uint32
	upcomingDate      string
}

func buildTVMazeSeasonTimeline(item core.MediaItem, details core.TvmazeShow, today string) tvmazeSeasonTimeline {
	var timeline tvmazeSeasonTimeline
	if details.Embedded == nil {
		return timeline
	}
	if previous := details.Embedded.PreviousEpisode; previous != nil && previous.Airdate != nil {
		timeline.latestAiredDate = *previous.Airdate
	}
	// The provider's own previous-episode date wins over a season end date.
	previousEpisodeDate := timeline.latestAiredDate != ""
	for _, season := range details.Embedded.Seasons {
		if season.PremiereDate == nil {
			continue
		}
		premiere := *season.PremiereDate
		if seasonStartsPremiere(item, season, premiere, today) {
			timeline.startedSeason = season.Number
			timeline.startedDate = premiere
		}
		if premiere <= today {
			if season.Number >= timeline.latestAiredSeason {
				timeline.latestAiredSeason = season.Number
				if !previousEpisodeDate {
					if season.EndDate != nil && *season.EndDate <= today {
						timeline.latestAiredDate = *season.EndDate
					} else {
						timeline.latestAiredDate = premiere
					}
				}
			}
			continue
		}
		if timeline.upcomingDate == "" || premiere < timeline.upcomingDate {
			timeline.upcomingDate = premiere
			timeline.upcomingSeason = season.Number
		}
	}
	return timeline
}

// seasonStartsPremiere reports whether this season's premiere is the one the
// user was waiting for: the first season of a fresh show, the season after the
// last one watched, or a newer season of a track-next-season title.
func seasonStartsPremiere(item core.MediaItem, season core.TvmazeSeason, premiere, today string) bool {
	watchedSeason := lo.FromPtr(item.Progress)
	firstSeasonPremiere := season.Number == 1 && watchedSeason == 0 &&
		(item.TotalUnits == nil || *item.TotalUnits == 0)
	watchedLatestSeasonPremiere := watchedSeason > 0 &&
		item.TotalUnits != nil && watchedSeason == *item.TotalUnits &&
		season.Number == watchedSeason+1
	// A tracked show re-arms on a newer season; the others stay pinned until the
	// user watches what they were waiting for.
	pinFree := item.PremiereStartedSeason == nil
	trackedRepin := core.WantsNextSeason(&item) && item.PremiereStartedSeason != nil &&
		season.Number > *item.PremiereStartedSeason
	return (pinFree || trackedRepin) && item.NextReleaseUnit != nil &&
		item.NextReleaseDate != nil && season.Number == *item.NextReleaseUnit &&
		*item.NextReleaseDate <= today && premiere <= today &&
		(firstSeasonPremiere || watchedLatestSeasonPremiere || core.WantsNextSeason(&item))
}

// An ended show has no future season to read a last air date from.
func (timeline *tvmazeSeasonTimeline) useEndedDateForLatestAired(item core.MediaItem, details core.TvmazeShow) {
	if timeline.latestAiredDate != "" || !item.HasStatus(core.MediaStatusEnded) || details.Ended == nil {
		return
	}
	timeline.latestAiredDate = *details.Ended
}

func applyTVMazeTimeline(item *core.MediaItem, timeline tvmazeSeasonTimeline, seasonOwned,
	watchOrderOwnsMetadata bool) bool {
	changed := false
	if timeline.startedSeason > 0 && !seasonOwned {
		item.PremiereStartedSeason = &timeline.startedSeason
		item.PremiereStartedDate = &timeline.startedDate
		changed = true
	}

	if timeline.latestAiredSeason > 0 &&
		(item.TotalUnits == nil || *item.TotalUnits != timeline.latestAiredSeason) && !seasonOwned {
		// Preserve watched progress when providers report fewer seasons. Once AniList
		// has a usable order, it owns the count because TVMaze sees only the newest title.
		watched := lo.FromPtr(item.Progress)
		if item.TotalUnits == nil || timeline.latestAiredSeason >= *item.TotalUnits ||
			(core.IsAnimeTagged(*item) && watched <= timeline.latestAiredSeason) {
			item.TotalUnits = &timeline.latestAiredSeason
			changed = true
		}
	}

	if !watchOrderOwnsMetadata {
		changed = setOptional(&item.NextReleaseUnit, timeline.upcomingSeason) || changed
		changed = setOptional(&item.NextReleaseDate, timeline.upcomingDate) || changed
	}

	// Reopen completed shows when episodes air after the user's progress mark,
	// including split cours whose season number does not change. A usable watch
	// order owns this timeline: reopening from TVMaze's single-season air date
	// would clear a completion the store then cannot explain, because the loader
	// ignores that date for such a title.
	if !seasonOwned {
		if core.ReopenAfterNewEpisodes(item, timeline.latestAiredDate) {
			slog.Info("TVMaze reopened completed show: newer episode aired after it was marked watched",
				"title", item.Title, "last_air_date", timeline.latestAiredDate)
			changed = true
		}
		// The last air date is only ever set, never cleared by a refresh.
		if timeline.latestAiredDate != "" &&
			(item.LastAirDate == nil || *item.LastAirDate != timeline.latestAiredDate) {
			item.LastAirDate = &timeline.latestAiredDate
			changed = true
		}
	}
	return changed
}

// setOptional stores value when it is non-zero and clears a stale one
// otherwise, reporting whether the field changed. Both callers treat their zero
// value as "the provider did not supply this", so one generic serves both.
func setOptional[T comparable](field **T, value T) bool {
	if field == nil {
		return false
	}
	current := *field
	var zero T
	if value == zero {
		if current == nil {
			return false
		}
		*field = nil
		return true
	}
	if current != nil && *current == value {
		return false
	}
	*field = &value
	return true
}
