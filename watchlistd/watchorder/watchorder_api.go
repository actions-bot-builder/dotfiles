// Maps watch-order records onto the API contract.

package watchorder

import (
	"slices"
	"strings"
	"time"

	"github.com/actions-bot-builder/dotfiles/watchlistd/anilist"
	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	storage "github.com/actions-bot-builder/dotfiles/watchlistd/storage"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
	"github.com/samber/lo"
)

func ApiWatchOrderView(record WatchOrderRecord) watchlistapi.WatchOrderRecord {
	orders, err := LoadWatchOrders(core.GetBaseDir())
	if err != nil {
		orders = map[string]WatchOrderRecord{}
	}
	// One metadata projection serves the view and the enrichment; neither
	// reads notes, synopsis, tags or genres.
	media := storage.LoadItemsMetadata()
	return EnrichWatchOrderView(ApiWatchOrderRecordWithMedia(record, media), record, orders, media)
}

func watchOrderMainWatchlistID(orders map[string]WatchOrderRecord, itemID string) string {
	wanted := strings.TrimSpace(itemID)
	if wanted == "" {
		return ""
	}
	for _, record := range orders {
		if strings.EqualFold(strings.TrimSpace(record.WatchlistID), wanted) {
			continue
		}
		for _, stored := range record.Items {
			entry := WatchOrderEntryWithOverrides(record, stored)
			if strings.EqualFold(strings.TrimSpace(entry.LinkedWatchlistID), wanted) && record.WatchlistID != "" {
				return record.WatchlistID
			}
		}
	}
	for _, record := range orders {
		if !strings.EqualFold(strings.TrimSpace(record.WatchlistID), wanted) {
			continue
		}
		var parent *WatchOrderStoredEntry
		for i := range record.Items {
			entry := WatchOrderEntryWithOverrides(record, record.Items[i])
			if entry.Section != WatchOrderSectionMain || strings.TrimSpace(entry.LinkedWatchlistID) == "" {
				continue
			}
			if parent == nil || entry.StartDate < parent.StartDate {
				parent = &entry
			}
		}
		if parent != nil && !strings.EqualFold(parent.LinkedWatchlistID, wanted) {
			return parent.LinkedWatchlistID
		}
	}
	return ""
}

func EnrichWatchOrderView(apiRec watchlistapi.WatchOrderRecord, rec WatchOrderRecord, orders map[string]WatchOrderRecord, media []core.MediaItem) watchlistapi.WatchOrderRecord {
	return EnrichWatchOrderViewWithTracking(apiRec, rec, orders, media,
		LoadWatchOrderTracking(core.GetBaseDir()))
}

func EnrichWatchOrderViewWithTracking(apiRec watchlistapi.WatchOrderRecord, rec WatchOrderRecord, orders map[string]WatchOrderRecord, media []core.MediaItem, tracking WatchOrderTracking) watchlistapi.WatchOrderRecord {
	if mainID := watchOrderMainWatchlistID(orders, rec.WatchlistID); mainID != "" {
		apiRec.MainWatchlistId = lo.ToPtr(mainID)
	}
	if apiRec.Items == nil || len(*apiRec.Items) != len(rec.Items) {
		return apiRec
	}
	byID := WatchOrderItemsByID(media)
	owner, ownerFound := byID[core.CleanID(rec.WatchlistID)]
	var ownerPtr *core.MediaItem
	if ownerFound {
		ownerPtr = &owner
	}
	var seasons WatchOrderSeasons
	ownerFinished := watchOrderOwnerFinished(ownerPtr)
	for i := range *apiRec.Items {
		entry := &(*apiRec.Items)[i]
		stored := WatchOrderEntryWithOverrides(rec, rec.Items[i])
		linked, found := WatchOrderEntryLink(rec, stored, byID, media)
		var linkedPtr *core.MediaItem
		if found {
			linkedPtr = &linked
			entry.LinkedWatchlistId = lo.ToPtr(linked.ID)
		}
		if entry.StatusState == nil || entry.StatusText == nil {
			if seasons.UnitByEntry == nil {
				seasons = BuildWatchOrderSeasons(rec)
			}
			state, text := watchOrderEntryStatus(rec, stored, linkedPtr, seasons)
			entry.StatusState, entry.StatusText = lo.ToPtr(state), lo.ToPtr(string(text))
		}
		state := lo.FromPtr(entry.StatusState)

		// Compare against the mark of the item the dialog was opened from.
		var markedAt time.Time
		if ownerFound {
			markedAt = LastWatchedMarkedAt(ownerPtr)
		} else if linkedPtr != nil {
			markedAt = LastWatchedMarkedAt(linkedPtr)
		}
		releasedAfterMark := entryIsNewAfterMark(stored.ToNode(), markedAt)
		tracksSide := WatchOrderTracksSide(stored, ownerPtr, tracking)
		// A finished title's other side stays NEW; its own old rows are back catalogue.
		newBadge := state != watchlistapi.WatchOrderStoredEntryStatusStateWatched &&
			tracksSide &&
			((stored.IsNew && releasedAfterMark) ||
				(ownerFinished && !found && watchOrderIsOtherSide(stored, ownerPtr)))
		entry.ReleasedAfterMark = lo.ToPtr(releasedAfterMark)
		entry.IsNewBadge = lo.ToPtr(newBadge)
	}
	return apiRec
}

func ApiWatchOrderRecord(rec WatchOrderRecord) watchlistapi.WatchOrderRecord {
	return ApiWatchOrderRecordWithMedia(rec, storage.LoadItemsMetadata())
}

// Owner's side first in release order, unless the user saved a manual order.
func watchOrderDisplayPositions(rec WatchOrderRecord, media []core.MediaItem) map[uint64]int {
	positions := make(map[uint64]int, len(rec.Items))
	ordered := make([]WatchOrderStoredEntry, 0, len(rec.Items))
	for _, stored := range rec.Items {
		ordered = append(ordered, WatchOrderEntryWithOverrides(rec, stored))
	}
	if !rec.ManualOrder {
		ownerReading := false
		if owner, found := watchOrderItemByID(media, rec.WatchlistID); found {
			ownerReading = owner.IsReadingOwner()
		}
		slices.SortStableFunc(ordered, func(left, right WatchOrderStoredEntry) int {
			return compareWatchOrderDisplay(left, right, ownerReading)
		})
	}
	for index, entry := range ordered {
		positions[uint64(entry.ID)] = index
	}
	return positions
}

// compareWatchOrderDisplay puts the owner's side first, then release order.
func compareWatchOrderDisplay(left, right WatchOrderStoredEntry, ownerReading bool) int {
	leftReading := left.Section == WatchOrderSectionReading
	rightReading := right.Section == WatchOrderSectionReading
	if leftReading != rightReading {
		if leftReading == ownerReading {
			return -1
		}
		return 1
	}
	return CompareNodes(left.ToNode(), right.ToNode())
}

func ApiWatchOrderRecordWithMedia(rec WatchOrderRecord, media []core.MediaItem) watchlistapi.WatchOrderRecord {
	seasons := BuildWatchOrderSeasons(rec)
	today := time.Now().UTC().Format(time.DateOnly)
	states := watchOrderEntryStates(rec, media, seasons, today)
	displayPositions := watchOrderDisplayPositions(rec, media)

	items := make([]watchlistapi.WatchOrderStoredEntry, 0, len(rec.Items))
	for _, stored := range rec.Items {
		item := WatchOrderEntryWithOverrides(rec, stored)
		items = append(items, watchOrderEntryToAPI(rec, item, seasons, states, displayPositions, today))
	}
	return watchOrderRecordToAPI(rec, seasons, items)
}

// watchOrderRowStatus is a row's place in the user's viewing order: the state
// the UI filters on, and the label it shows.
type watchOrderRowStatus struct {
	state watchlistapi.WatchOrderStoredEntryStatusState
	text  watchOrderStatusLabel
}

// watchOrderEntryStates is the first pass: no row's status is final until every
// other row's is known, because a row is "missed" only when an earlier one is
// unwatched.
func watchOrderEntryStates(rec WatchOrderRecord, media []core.MediaItem, seasons WatchOrderSeasons,
	today string) map[uint64]watchOrderRowStatus {
	byID := WatchOrderItemsByID(media)
	states := make(map[uint64]watchOrderRowStatus, len(rec.Items))
	for _, stored := range rec.Items {
		item := WatchOrderEntryWithOverrides(rec, stored)
		linked, found := WatchOrderEntryLink(rec, item, byID, media)
		var linkedPtr *core.MediaItem
		if found {
			linkedPtr = &linked
		}
		state, text := watchOrderEntryStatusOn(rec, item, linkedPtr, seasons, today)
		states[uint64(item.ID)] = watchOrderRowStatus{state: state, text: text}
	}
	return states
}

func watchOrderEntryToAPI(rec WatchOrderRecord, item WatchOrderStoredEntry, seasons WatchOrderSeasons,
	states map[uint64]watchOrderRowStatus, displayPositions map[uint64]int,
	today string) watchlistapi.WatchOrderStoredEntry {
	// NumberByEntry, not the unit: a split cour's batch shares the season.
	season := seasons.NumberByEntry[uint64(item.ID)]
	_, hasSeasonOverride := WatchOrderSeasonOverride(rec, item)
	_, hasLinkOverride := rec.entryOverride(uint64(item.ID), WatchOrderOverrideFieldLinkedWatchlistID)
	status := states[uint64(item.ID)]
	missingEarlier := []string{}
	if item.ToNode().IsVideoFormat() {
		missingEarlier = missingEarlierEntries(rec, item, states)
	}
	return watchlistapi.WatchOrderStoredEntry{
		Id:                int64(item.ID),
		IdMal:             lo.ToPtr(int64(item.IDMal)),
		TitleEnglish:      lo.ToPtr(item.TitleEnglish),
		TitleRomaji:       lo.ToPtr(item.TitleRomaji),
		SiteUrl:           lo.ToPtr(item.SiteURL),
		Format:            lo.ToPtr(string(item.Format)),
		Episodes:          lo.ToPtr(item.Episodes),
		Status:            lo.ToPtr(string(item.Status)),
		StartDate:         lo.ToPtr(item.StartDate),
		CoverImage:        lo.ToPtr(item.CoverImage),
		Section:           lo.ToPtr(watchlistapi.WatchOrderStoredEntrySection(item.Section)),
		AnchorId:          lo.ToPtr(int64(item.AnchorID)),
		New:               lo.ToPtr(item.IsNew),
		Seen:              lo.EmptyableToPtr(item.Seen),
		LinkedWatchlistId: lo.EmptyableToPtr(item.LinkedWatchlistID),
		Season:            lo.ToPtr(season),
		SeasonStarted:     lo.ToPtr(WatchOrderEntryAired(item, today)),
		HasSeasonOverride: lo.ToPtr(hasSeasonOverride),
		Ignored:           lo.ToPtr(WatchOrderEntryIgnored(rec, item)),
		HasLinkOverride:   lo.ToPtr(hasLinkOverride),
		StatusState:       lo.ToPtr(status.state),
		StatusText:        lo.ToPtr(string(status.text)),
		ReleasedAfterMark: lo.ToPtr(false),
		IsNewBadge:        lo.ToPtr(false),
		DisplayOrder:      lo.ToPtr(displayPositions[uint64(item.ID)]),
		MissingEarlier:    lo.ToPtr(missingEarlier),
	}
}

func watchOrderRecordToAPI(rec WatchOrderRecord, seasons WatchOrderSeasons,
	items []watchlistapi.WatchOrderStoredEntry) watchlistapi.WatchOrderRecord {
	var latestAiringID *int64
	if node, ok := LatestAiringEntry(rec); ok {
		latestAiringID = lo.ToPtr(int64(node.ID))
	}
	var continuation *string
	if value, ok := seasons.Continuation[seasons.Count]; ok {
		continuation = lo.ToPtr(value)
	}
	overrides := WatchOrderOverridesToAPI(rec.Overrides)
	if overrides == nil {
		overrides = map[string]map[string]string{}
	}
	return watchlistapi.WatchOrderRecord{
		AiredUnits:            lo.ToPtr(seasons.AiredUnits()),
		Continuation:          continuation,
		LatestAiringAnilistId: latestAiringID,
		AnilistId:             lo.ToPtr(int64(rec.AniListID)),
		Title:                 rec.Title,
		WatchlistId:           lo.EmptyableToPtr(rec.WatchlistID),
		LastCheckedAt:         rec.LastCheckedAt,
		Items:                 &items,
		Overrides:             lo.ToPtr(overrides),
		ManualOrder:           lo.ToPtr(rec.ManualOrder),
	}
}

func DomainWatchOrderRecord(apiRec watchlistapi.WatchOrderRecord) WatchOrderRecord {
	rec := WatchOrderRecord{
		AniListID:     FlexUint64(lo.FromPtr(apiRec.AnilistId)),
		WatchlistID:   lo.FromPtr(apiRec.WatchlistId),
		Title:         apiRec.Title,
		LastCheckedAt: apiRec.LastCheckedAt,
		Overrides:     WatchOrderOverridesFromAPI(lo.FromPtr(apiRec.Overrides)),
		ManualOrder:   lo.FromPtr(apiRec.ManualOrder),
	}
	if apiRec.Items != nil {
		for _, item := range *apiRec.Items {
			sec := WatchOrderSectionMain
			if item.Section != nil {
				sec = WatchOrderSection(*item.Section)
			}
			rec.Items = append(rec.Items, WatchOrderStoredEntry{
				ID:                FlexUint64(item.Id),
				IDMal:             FlexUint64(lo.FromPtr(item.IdMal)),
				TitleEnglish:      lo.FromPtr(item.TitleEnglish),
				TitleRomaji:       lo.FromPtr(item.TitleRomaji),
				SiteURL:           lo.FromPtr(item.SiteUrl),
				Format:            anilist.MediaFormat(lo.FromPtr(item.Format)),
				Episodes:          lo.FromPtr(item.Episodes),
				Status:            anilist.MediaStatus(lo.FromPtr(item.Status)),
				StartDate:         lo.FromPtr(item.StartDate),
				CoverImage:        lo.FromPtr(item.CoverImage),
				Section:           sec,
				AnchorID:          FlexUint64(lo.FromPtr(item.AnchorId)),
				IsNew:             lo.FromPtr(item.New),
				Seen:              lo.FromPtr(item.Seen),
				LinkedWatchlistID: lo.FromPtr(item.LinkedWatchlistId),
			})
		}
	}
	return rec
}
