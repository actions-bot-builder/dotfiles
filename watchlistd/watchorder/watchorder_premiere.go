// Season counts and premiere pins derived from the watch order.

package watchorder

import (
	"slices"
	"strings"
	"time"

	"github.com/actions-bot-builder/dotfiles/watchlistd/anilist"
	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	storage "github.com/actions-bot-builder/dotfiles/watchlistd/storage"
	"github.com/samber/lo"
)

const watchOrderReleaseDateTBA = "TBA"

// `before` is the item as read before the repair ran; only the fields the repair
// changed are written, so a client edit that landed meanwhile survives.
func PersistWatchOrderItemState(before, refreshed core.MediaItem) error {
	if strings.TrimSpace(refreshed.ID) == "" {
		return nil
	}
	return storage.UpdateItemWatchOrderState(refreshed.ID, func(current *core.MediaItem) {
		storage.MergeWatchOrderRefreshState(current, before, refreshed)
	})
}

// Progress is a floor: a count the user already watched never disappears.
// A partial graph does lower the count to the seasons it still lists; that is
// the same repair that drops a phantom season a provider invented, and the next
// complete walk raises it again, so it is not guarded against.
func ApplyFranchiseSeasonCount(item *core.MediaItem, seasons WatchOrderSeasons) bool {
	if item == nil || seasons.Count <= 0 {
		return false
	}
	// Units, not seasons: a split cour's second batch is still owed.
	wanted := uint32(seasons.Count)
	if progress := lo.FromPtr(item.Progress); progress > wanted {
		wanted = progress
	}
	if item.TotalUnits != nil && *item.TotalUnits == wanted {
		return false
	}
	// Keep counts backed by aired continuation batches; premiere logic can pin
	// the count one unit above the season number for these batches.
	if item.TotalUnits != nil && *item.TotalUnits > wanted &&
		*item.TotalUnits <= uint32(seasons.AiredUnits()) {
		return false
	}
	item.TotalUnits = &wanted
	return true
}

// Drops stale premiere pins but keeps dates for seasons AniList has not listed yet.
func ReconcilePremiereState(item *core.MediaItem, seasons WatchOrderSeasons) bool {
	if item == nil || item.PremiereStartedSeason == nil {
		return false
	}
	season := int(*item.PremiereStartedSeason)
	date := strings.TrimSpace(lo.FromPtr(item.PremiereStartedDate))
	if date == "" {
		return false
	}
	starts, seasonIsKnown := seasons.StartsBySeason[season]
	if seasonIsKnown && slices.Contains(starts, date) {
		return false
	}
	clear := func() bool {
		item.PremiereStartedSeason = nil
		item.PremiereStartedDate = nil
		return true
	}
	if owner, ok := seasons.SeasonByStart[date]; ok && owner != season {
		// A split cour continues the season the viewer already watched, so its pin
		// sits one past that season (watched+1) to make the next unit -- and the
		// NEW SEASON badge -- fire. That is not a stale pin.
		if season == owner+1 && date == seasons.Continuation[owner] {
			return false
		}
		return clear()
	}
	if _, ok := seasons.StartsBySeason[season]; ok {
		return clear()
	}
	// A provider announced a season AniList has not listed yet, so its date is
	// not one the record knows (TVMaze dates never match AniList's); keep it.
	return false
}

// markMainShowAsNew pins the newest mainline season using the franchise layout,
// not a provider season-count increment.
func MarkMainShowAsNew(item *core.MediaItem, newMainEntries []WatchOrderStoredEntry,
	seasons WatchOrderSeasons, today string) bool {
	if item == nil || len(newMainEntries) == 0 {
		return false
	}

	var newest *WatchOrderStoredEntry
	newestSeason := 0
	for i := range newMainEntries {
		entry := &newMainEntries[i]
		if !IsSeriesSeasonFormat(entry.Format) {
			continue
		}
		// Rows AniList only just revealed but that aired before the user's mark
		// are back catalogue, not a new season.
		if !entry.IsNew {
			continue
		}
		season := seasons.NumberByEntry[uint64(entry.ID)]
		if season <= 0 {
			continue
		}
		if newest == nil || season > newestSeason {
			newest = entry
			newestSeason = season
		}
	}
	if newest == nil || newestSeason <= int(lo.FromPtr(item.Progress)) {
		return false
	}

	targetSeason := uint32(newestSeason)
	startDate := strings.TrimSpace(newest.StartDate)

	switch {
	case startDate != "" && startDate > today:
		item.NextReleaseDate = &startDate
		item.NextReleaseUnit = &targetSeason
		item.Status = lo.ToPtr(string(core.MediaStatusUpcoming))
	case startDate != "":
		item.PremiereStartedSeason = &targetSeason
		item.PremiereStartedDate = &startDate
		if item.TotalUnits == nil || *item.TotalUnits < targetSeason {
			item.TotalUnits = &targetSeason
		}
		item.TrackNextSeason = lo.ToPtr(true)
		item.Status = lo.ToPtr(string(core.MediaStatusRunning))
		if newest.Status == anilist.MediaStatusReleasing {
			item.Status = lo.ToPtr(string(core.MediaStatusAiring))
		}
	default:
		// TBA: arm NextReleaseDate for has_upcoming_release.
		item.NextReleaseDate = lo.ToPtr(watchOrderReleaseDateTBA)
		item.NextReleaseUnit = &targetSeason
		item.TrackNextSeason = lo.ToPtr(true)
	}
	return true
}

func nextMainSeason(record WatchOrderRecord, today string) (WatchOrderNode, bool) {
	var newest WatchOrderNode
	found := false
	for _, entry := range record.Items {
		if WatchOrderEntryIgnored(record, entry) {
			continue
		}
		// Keep announced mainline rows with unknown format; AniList may not have
		// supplied their format or start date yet.
		unannouncedSeason := entry.Format == "" && entry.Status == anilist.MediaStatusNotYetReleased
		if entry.Section != WatchOrderSectionMain ||
			(!IsSeriesSeasonFormat(entry.Format) && !unannouncedSeason) {
			continue
		}
		start := strings.TrimSpace(entry.StartDate)
		hasStarted := start != "" && start <= today && entry.Status != anilist.MediaStatusNotYetReleased
		if hasStarted {
			continue
		}
		node := entry.ToNode()
		if !found || CompareNodes(node, newest) > 0 {
			newest = node
			found = true
		}
	}
	return newest, found
}

func armedPremiereDate(item *core.MediaItem) (string, bool) {
	if item == nil || item.NextReleaseDate == nil {
		return "", false
	}
	date := strings.TrimSpace(*item.NextReleaseDate)
	parsed, err := time.Parse(time.DateOnly, date)
	if err != nil {
		return "", false
	}
	return parsed.Format(time.DateOnly), true
}

// upcomingRelease is the next dated thing a franchise will put out: the date
// the calendar shows, the viewing unit it belongs to, and whether it is a
// mainline season (which turns the show itself into an upcoming one).
// A unit of 0 marks a dated release without a season number.
type upcomingRelease struct {
	date       string
	unit       *uint32
	mainSeason bool
}

func ArmUpcomingRelease(item *core.MediaItem, record WatchOrderRecord, today string) bool {
	if item == nil || !item.IsTV() {
		return false
	}
	if int(lo.FromPtr(item.Progress)) <= 0 && !core.WantsNextSeason(item) {
		return false
	}

	changed := dropPassedNonSeasonPremiere(item, today)
	seasons := BuildWatchOrderSeasonsForDate(record, today)
	release, found := nextDatedRelease(record, item, seasons, today)
	if !found {
		release, found = undatedNextSeasonRelease(record, item, seasons, today)
		if !found {
			// Nothing dated ahead of today. A record that lost its future row to a
			// partial graph keeps the date it already armed rather than clearing it.
			return changed
		}
	}
	return applyUpcomingRelease(item, release) || changed
}

// Non-season releases do not pass through applyTrackedSeasonPremiere. Drop their
// date after it passes so an old movie premiere is not left on the calendar
// indefinitely.
func dropPassedNonSeasonPremiere(item *core.MediaItem, today string) bool {
	if item.NextReleaseUnit != nil && *item.NextReleaseUnit != 0 {
		return false
	}
	date, valid := armedPremiereDate(item)
	if !valid || date > today {
		return false
	}
	item.NextReleaseDate = nil
	return true
}

// nextDatedRelease is the earliest entry that starts after today.
func nextDatedRelease(record WatchOrderRecord, item *core.MediaItem, seasons WatchOrderSeasons,
	today string) (upcomingRelease, bool) {
	var next upcomingRelease
	found := false
	for _, entry := range record.Items {
		if WatchOrderEntryIgnored(record, entry) {
			continue
		}
		node := entry.ToNode()
		if !node.IsVideoFormat() {
			continue
		}
		date := strings.TrimSpace(entry.StartDate)
		if _, err := time.Parse(time.DateOnly, date); err != nil || date <= today {
			continue
		}
		if found && date >= next.date {
			continue
		}
		next = upcomingRelease{
			date:       date,
			unit:       releaseUnitForEntry(item, entry, node, seasons),
			mainSeason: entry.Section == WatchOrderSectionMain && IsSeriesSeasonFormat(node.Format),
		}
		found = true
	}
	return next, found
}

func releaseUnitForEntry(item *core.MediaItem, entry WatchOrderStoredEntry, node WatchOrderNode,
	seasons WatchOrderSeasons) *uint32 {
	if entry.Section != WatchOrderSectionMain || !IsSeriesSeasonFormat(node.Format) {
		// Zero distinguishes a dated franchise release without a season number from
		// legacy TVMaze dates that infer one from TotalUnits.
		zero := uint32(0)
		return &zero
	}
	// Use the franchise numbering; a new batch after watched progress is the next
	// viewing unit even when it shares that season's number.
	season := seasons.NumberByEntry[uint64(entry.ID)]
	if watched := int(lo.FromPtr(item.Progress)); season <= watched {
		season = watched + 1
	}
	unit := uint32(season)
	return &unit
}

// undatedNextSeasonRelease is the mainline season that follows the watched one.
func undatedNextSeasonRelease(record WatchOrderRecord, item *core.MediaItem, seasons WatchOrderSeasons,
	today string) (upcomingRelease, bool) {
	node, exists := nextMainSeason(record, today)
	if !exists {
		return upcomingRelease{}, false
	}
	season := seasons.NumberByEntry[node.ID]
	if season <= 0 {
		season = int(lo.FromPtr(item.TotalUnits)) + 1
	}
	date := strings.TrimSpace(node.StartDate)
	if date == "" {
		date = watchOrderReleaseDateTBA
	}
	unit := uint32(season)
	return upcomingRelease{date: date, unit: &unit, mainSeason: true}, true
}

func applyUpcomingRelease(item *core.MediaItem, release upcomingRelease) bool {
	changed := false
	if item.NextReleaseDate == nil || *item.NextReleaseDate != release.date {
		item.NextReleaseDate = &release.date
		changed = true
	}
	if (item.NextReleaseUnit == nil) != (release.unit == nil) ||
		(item.NextReleaseUnit != nil && release.unit != nil && *item.NextReleaseUnit != *release.unit) {
		item.NextReleaseUnit = release.unit
		changed = true
	}
	if item.TrackNextSeason == nil || !*item.TrackNextSeason {
		item.TrackNextSeason = lo.ToPtr(true)
		changed = true
	}
	if release.mainSeason && !item.HasStatus(core.MediaStatusUpcoming) {
		item.Status = lo.ToPtr(string(core.MediaStatusUpcoming))
		changed = true
	}
	return changed
}

func ApplyTrackedSeasonPremiere(item *core.MediaItem, record WatchOrderRecord, today string) bool {
	pending, armed := armedPremiereDate(item)
	if !armed || pending > today {
		return false
	}
	armedSeason := int(lo.FromPtr(item.NextReleaseUnit))
	seasons := BuildWatchOrderSeasonsForDate(record, today)

	var newest WatchOrderNode
	newestSeason := 0
	found := false
	for _, entry := range record.Items {
		if WatchOrderEntryIgnored(record, entry) {
			continue
		}
		if entry.Section != WatchOrderSectionMain || !IsSeriesSeasonFormat(entry.Format) {
			continue
		}
		start := strings.TrimSpace(entry.StartDate)
		if start == "" || start > today {
			continue
		}
		// An announced season has not premiered, however the stored date reads.
		if entry.Status == anilist.MediaStatusNotYetReleased {
			continue
		}
		node := entry.ToNode()
		// Use the franchise layout rather than relying on the title's numbering.
		season := uint32(seasons.NumberByEntry[uint64(entry.ID)])
		if start != pending && int(season) != armedSeason {
			continue
		}
		// A later batch after watched progress is the next unit, not a repeat of
		// the season already completed.
		if watched := int(lo.FromPtr(item.Progress)); season > 0 && int(season) <= watched {
			season = uint32(watched + 1)
		}
		if start == pending && armedSeason > int(season) {
			season = uint32(armedSeason)
		}
		if int(season) == 0 {
			if armedSeason <= 0 {
				continue
			}
			season = uint32(armedSeason)
		}
		if found && (int(season) < newestSeason ||
			(int(season) == newestSeason && start <= newest.StartDate)) {
			continue
		}
		newest = node
		newestSeason = int(season)
		found = true
	}
	if !found {
		return false
	}
	if item.PremiereStartedSeason != nil && int(*item.PremiereStartedSeason) >= newestSeason {
		return false
	}

	season := uint32(newestSeason)
	item.PremiereStartedSeason = &season
	item.PremiereStartedDate = lo.ToPtr(newest.StartDate)
	if item.TotalUnits == nil || *item.TotalUnits < season {
		item.TotalUnits = &season
	}
	item.NextReleaseDate = nil
	item.NextReleaseUnit = nil
	item.TrackNextSeason = lo.ToPtr(true)
	if newest.Status == anilist.MediaStatusReleasing {
		item.Status = lo.ToPtr(string(core.MediaStatusAiring))
	} else {
		item.Status = lo.ToPtr(string(core.MediaStatusRunning))
	}
	return true
}

func IsAnimeItem(item core.MediaItem, orders map[string]WatchOrderRecord) bool {
	if core.IsAnimeTagged(item) {
		return true
	}
	_, _, found := FindWatchOrderRecord(orders, item.ID, 0, item.Title)
	return found
}
