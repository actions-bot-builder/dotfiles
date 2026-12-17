// Row status: which entries are watched, skipped or missing.

package watchlist

import (
	"fmt"
	"slices"
	"strings"
	"time"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
	"github.com/samber/lo"
)

type watchOrderStatusLabel string

const (
	watchOrderStatusTextIgnored    watchOrderStatusLabel = "Ignored"
	watchOrderStatusTextWatched    watchOrderStatusLabel = "Watched"
	watchOrderStatusTextMissing    watchOrderStatusLabel = "Not added"
	watchOrderStatusTextNotStarted watchOrderStatusLabel = "Not started"
	watchOrderStatusTextWatching   watchOrderStatusLabel = "Watching"
)

// A row status pairs the state with the label the client shows. Keeping each
// pairing in one place stops a state from shipping with the wrong label.
func watchedRow() (watchlistapi.WatchOrderStoredEntryStatusState, watchOrderStatusLabel) {
	return watchlistapi.WatchOrderStoredEntryStatusStateWatched, watchOrderStatusTextWatched
}

func ignoredRow() (watchlistapi.WatchOrderStoredEntryStatusState, watchOrderStatusLabel) {
	return watchlistapi.WatchOrderStoredEntryStatusStateIgnored, watchOrderStatusTextIgnored
}

func missingRow() (watchlistapi.WatchOrderStoredEntryStatusState, watchOrderStatusLabel) {
	return watchlistapi.WatchOrderStoredEntryStatusStateMissing, watchOrderStatusTextMissing
}

func notStartedRow() (watchlistapi.WatchOrderStoredEntryStatusState, watchOrderStatusLabel) {
	return watchlistapi.WatchOrderStoredEntryStatusStateNotStarted, watchOrderStatusTextNotStarted
}

func watchingRow() (watchlistapi.WatchOrderStoredEntryStatusState, watchOrderStatusLabel) {
	return watchlistapi.WatchOrderStoredEntryStatusStateInProgress, watchOrderStatusTextWatching
}

func watchOrderItemsByID(media []MediaItem) map[string]MediaItem {
	byID := make(map[string]MediaItem, len(media))
	for _, item := range media {
		byID[cleanID(item.ID)] = item
	}
	return byID
}

// watchOrderItemByID finds one item without building the whole id map; callers
// that need a single owner must not pay for a snapshot-wide copy.
func watchOrderItemByID(media []MediaItem, itemID string) (MediaItem, bool) {
	wanted := cleanID(itemID)
	for _, item := range media {
		if cleanID(item.ID) == wanted {
			return item, true
		}
	}
	return MediaItem{}, false
}

func watchOrderTitlesMatch(item MediaItem, entry WatchOrderStoredEntry) bool {
	title := strings.TrimSpace(item.Title)
	return title != "" && (strings.EqualFold(title, strings.TrimSpace(entry.TitleEnglish)) ||
		strings.EqualFold(title, strings.TrimSpace(entry.TitleRomaji)))
}

// Pin wins (empty means unlinked), then a matching stored link, then title match.
func watchOrderEntryLink(record WatchOrderRecord, entry WatchOrderStoredEntry,
	byID map[string]MediaItem, media []MediaItem) (MediaItem, bool) {
	if linked, found := watchOrderEntryExplicitLink(record, entry, byID, media); found {
		return linked, found
	}
	if entry.Section == WatchOrderSectionMain && isSeriesSeasonFormat(entry.Format) {
		if owner, found := byID[cleanID(record.WatchlistID)]; found {
			return owner, true
		}
	}
	return MediaItem{}, false
}

// watchOrderEntryExplicitLink names the watchlist item this entry itself stands
// for, without the owner fallback a main row gets. Callers that must tell a
// season apart from the franchise row it belongs to need the difference.
func watchOrderEntryExplicitLink(record WatchOrderRecord, entry WatchOrderStoredEntry,
	byID map[string]MediaItem, media []MediaItem) (MediaItem, bool) {
	if value, pinned := record.entryOverride(uint64(entry.ID), watchOrderOverrideFieldLinkedWatchlistID); pinned {
		linked, found := byID[cleanID(value)]
		return linked, found
	}
	if linkedID := strings.TrimSpace(entry.LinkedWatchlistID); linkedID != "" {
		if linked, found := byID[cleanID(linkedID)]; found && watchOrderTitlesMatch(linked, entry) {
			return linked, true
		}
	}
	// A manga sharing the anime's title is a different row; matching by title
	// alone handed the TV item to the reading entry.
	readingRow := entry.Section == WatchOrderSectionReading
	for _, candidate := range media {
		if isReadingType(candidate.Type) != readingRow {
			continue
		}
		if watchOrderTitlesMatch(candidate, entry) {
			return candidate, true
		}
	}
	return MediaItem{}, false
}

func watchOrderEntryStatus(record WatchOrderRecord, entry WatchOrderStoredEntry, linked *MediaItem,
	seasons WatchOrderSeasons) (watchlistapi.WatchOrderStoredEntryStatusState, watchOrderStatusLabel) {
	return watchOrderEntryStatusOn(record, entry, linked, seasons,
		time.Now().UTC().Format(time.DateOnly))
}

func watchOrderEntryStatusOn(record WatchOrderRecord, entry WatchOrderStoredEntry, linked *MediaItem,
	seasons WatchOrderSeasons, today string) (watchlistapi.WatchOrderStoredEntryStatusState, watchOrderStatusLabel) {
	if watchOrderEntryIgnored(record, entry) {
		return ignoredRow()
	}
	if linked == nil {
		if entry.Seen {
			return watchedRow()
		}
		return missingRow()
	}
	// Episode and chapter progress never cross media kinds.
	linkedReading := isReadingType(linked.Type)
	if entry.Section == WatchOrderSectionReading {
		if !linkedReading {
			return seenOrNotStarted(entry)
		}
		return readingEntryStatus(linked)
	}
	if linkedReading {
		return seenOrNotStarted(entry)
	}

	firstUnit := seasons.firstUnit()
	if season := seasons.unitForEntry(entry); season > 0 {
		return numberedEntryStatus(entry, linked, record, season, firstUnit, today)
	}
	return unnumberedEntryStatus(entry, linked, record, firstUnit)
}

// linkedToOwnerRow reports the linked item is the franchise row itself, whose
// unmarked playback cannot be credited to a later season.
func linkedToOwnerRow(record WatchOrderRecord, linked *MediaItem) bool {
	return cleanID(linked.ID) == cleanID(record.WatchlistID)
}

// seenOrNotStarted is all a row can say when the user's own copy of that title
// is not the one being compared.
func seenOrNotStarted(entry WatchOrderStoredEntry) (watchlistapi.WatchOrderStoredEntryStatusState, watchOrderStatusLabel) {
	if entry.Seen {
		return watchedRow()
	}
	return notStartedRow()
}

func readingEntryStatus(linked *MediaItem) (watchlistapi.WatchOrderStoredEntryStatusState, watchOrderStatusLabel) {
	if linked.IsCompleted() {
		return watchedRow()
	}
	progress := lo.FromPtr(linked.Progress)
	if progress > 0 {
		if total := lo.FromPtr(linked.TotalUnits); total > 0 {
			return watchlistapi.WatchOrderStoredEntryStatusStateInProgress,
				watchOrderStatusLabel(fmt.Sprintf("%s %d / %d", watchOrderStatusTextWatching, progress, total))
		}
		return watchlistapi.WatchOrderStoredEntryStatusStateInProgress,
			watchOrderStatusLabel(fmt.Sprintf("%s %d", watchOrderStatusTextWatching, progress))
	}
	if linked.HasPlaybackHistory() {
		return watchingRow()
	}
	return notStartedRow()
}

// numberedEntryStatus reads a row the franchise numbering has placed: watching
// the season before it is progress even before the row itself airs.
func numberedEntryStatus(entry WatchOrderStoredEntry, linked *MediaItem, record WatchOrderRecord,
	season int, firstUnit int, today string) (watchlistapi.WatchOrderStoredEntryStatusState, watchOrderStatusLabel) {
	if !watchOrderEntryAired(entry, today) {
		return seenOrNotStarted(entry)
	}
	progress := lo.FromPtr(linked.Progress)
	if progress >= uint32(season) {
		return watchedRow()
	}
	if progress > 0 && progress+1 == uint32(season) {
		return watchingRow()
	}
	// A linked later season only proves unit 1 from unmarked playback.
	playbackProvesThisRow := !linkedToOwnerRow(record, linked) || firstUnit == 0
	if progress == 0 && linked.HasPlaybackHistory() &&
		(playbackProvesThisRow || season == firstUnit) {
		return watchingRow()
	}
	return notStartedRow()
}

// unnumberedEntryStatus reads a row without a franchise unit: a movie, a pinned
// season, or an entry the walk could not place.
func unnumberedEntryStatus(entry WatchOrderStoredEntry, linked *MediaItem,
	record WatchOrderRecord, firstUnit int) (watchlistapi.WatchOrderStoredEntryStatusState, watchOrderStatusLabel) {
	if linked.IsMovie() {
		if linked.IsCompleted() {
			return watchedRow()
		}
		if linked.HasPlaybackHistory() {
			return watchingRow()
		}
		return notStartedRow()
	}
	if _, pinned := watchOrderSeasonOverride(record, entry); pinned && linked.IsTV() {
		return seenOrNotStarted(entry)
	}
	if linked.IsCompleted() {
		return watchedRow()
	}
	// A linked later season only proves unit 1 from unmarked playback.
	if linked.HasPlaybackHistory() && (!linkedToOwnerRow(record, linked) || firstUnit == 0) {
		return watchingRow()
	}
	return notStartedRow()
}

// Only mainline rows count as steps; side stories and reading are extras.
func missingEarlierEntries(record WatchOrderRecord, target WatchOrderStoredEntry,
	states map[uint64]watchOrderRowStatus) []string {
	targetStart := strings.TrimSpace(target.StartDate)
	if targetStart == "" || !target.ToNode().IsVideoFormat() ||
		target.Section != WatchOrderSectionMain {
		return []string{}
	}
	missing := make([]string, 0)
	for _, stored := range record.Items {
		if uint64(stored.ID) == uint64(target.ID) {
			continue
		}
		entry := watchOrderEntryWithOverrides(record, stored)
		node := entry.ToNode()
		if !node.IsVideoFormat() || entry.Section != WatchOrderSectionMain {
			continue
		}
		start := strings.TrimSpace(node.StartDate)
		startsAtOrAfterTarget := start == "" || start >= targetStart
		hangsOffTheTargetRow := uint64(entry.AnchorID) == uint64(target.ID)
		if startsAtOrAfterTarget || hangsOffTheTargetRow {
			continue
		}
		state := states[uint64(entry.ID)].state
		if state == watchlistapi.WatchOrderStoredEntryStatusStateWatched ||
			state == watchlistapi.WatchOrderStoredEntryStatusStateIgnored {
			continue
		}
		if title := node.DisplayTitle(); title != "" && !slices.Contains(missing, title) {
			missing = append(missing, title)
		}
	}
	return missing
}

type watchOrderTracking struct {
	anime []string
	manga []string
}

func loadWatchOrderTracking(baseDir string) watchOrderTracking {
	cfg, _ := readMymediaConfigIfPresent(baseDir)
	return watchOrderTracking{anime: cfg.WatchOrderTrackAnime, manga: cfg.WatchOrderTrackManga}
}

func (tracking watchOrderTracking) tracks(ids []string, itemID string) bool {
	itemID = strings.TrimSpace(itemID)
	if itemID == "" {
		return false
	}
	for _, id := range ids {
		if strings.EqualFold(strings.TrimSpace(id), itemID) {
			return true
		}
	}
	return false
}

func watchOrderTracksSide(entry WatchOrderStoredEntry, owner *MediaItem, tracking watchOrderTracking) bool {
	reading := entry.Section == WatchOrderSectionReading
	if owner == nil {
		return !reading
	}
	ownerReading := owner.isReadingOwner()
	if reading {
		return ownerReading || tracking.tracks(tracking.manga, owner.ID)
	}
	return !ownerReading || tracking.tracks(tracking.anime, owner.ID)
}
