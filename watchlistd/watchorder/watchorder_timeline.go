// Builds the order a selected show's franchise is watched in.

package watchorder

import (
	"slices"
	"strings"
	"time"

	"github.com/actions-bot-builder/dotfiles/watchlistd/anilist"
	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
)

const LegacyAniListRelationChild anilist.MediaRelation = "CHILD" // Current schema omits it, but legacy relation data still contains this value.

func BuildWatchOrderTimeline(selectedNode WatchOrderNode, nodesMap map[uint64]WatchOrderNode, relations []AniListRelation) AnimeWatchOrderTimeline {
	timeline := AnimeWatchOrderTimeline{
		Selected:            selectedNode,
		SideStoryAnchorByID: make(map[uint64]uint64),
	}
	mainIDs := mainStorylineIDs(selectedNode.ID, nodesMap, relations)
	rootID := mainStorylineRoot(selectedNode.ID, relations, mainIDs)

	orderedIDs := make(map[uint64]bool)
	appendSequelChain(&timeline, rootID, nodesMap, relations, mainIDs, orderedIDs)

	// Seasons without a sequel link still belong on the mainline, sorted by date.
	var unordered []uint64
	for id := range mainIDs {
		if !orderedIDs[id] {
			unordered = append(unordered, id)
		}
	}
	slices.SortFunc(unordered, func(a, b uint64) int {
		return CompareNodes(nodesMap[a], nodesMap[b])
	})
	for _, id := range unordered {
		timeline.MainStoryline = append(timeline.MainStoryline, nodesMap[id])
	}

	appendRelatedNodes(&timeline, relations, mainIDs)
	return timeline
}

// Walking both PREQUEL and SEQUEL edges keeps the mainline joined when a
// provider only records one direction of the link.
func mainStorylineIDs(selectedID uint64, nodesMap map[uint64]WatchOrderNode, relations []AniListRelation) map[uint64]bool {
	mainIDs := make(map[uint64]bool)
	pending := []uint64{selectedID}
	for len(pending) > 0 {
		id := pending[len(pending)-1]
		pending = pending[:len(pending)-1]
		if mainIDs[id] {
			continue
		}
		mainIDs[id] = true

		for _, rel := range relations {
			if rel.RelationType != anilist.MediaRelationPrequel && rel.RelationType != anilist.MediaRelationSequel {
				continue
			}
			if neighbor, ok := relationNeighbor(rel, id); ok && nodesMap[neighbor].ID > 0 {
				pending = append(pending, neighbor)
			}
		}
	}
	return mainIDs
}

func mainStorylineRoot(selectedID uint64, relations []AniListRelation, mainIDs map[uint64]bool) uint64 {
	rootID := selectedID
	seen := make(map[uint64]bool)
	for !seen[rootID] {
		seen[rootID] = true
		prequelID := predecessorOf(rootID, relations, mainIDs)
		if prequelID == 0 || seen[prequelID] {
			break
		}
		rootID = prequelID
	}
	return rootID
}

func appendSequelChain(timeline *AnimeWatchOrderTimeline, id uint64, nodesMap map[uint64]WatchOrderNode, relations []AniListRelation, mainIDs, orderedIDs map[uint64]bool) {
	if orderedIDs[id] || nodesMap[id].ID == 0 {
		return
	}
	orderedIDs[id] = true
	timeline.MainStoryline = append(timeline.MainStoryline, nodesMap[id])

	sequels := successorsOf(id, relations, mainIDs)
	slices.SortFunc(sequels, func(a, b uint64) int {
		return CompareNodes(nodesMap[a], nodesMap[b])
	})
	for _, sequel := range sequels {
		appendSequelChain(timeline, sequel, nodesMap, relations, mainIDs, orderedIDs)
	}
}

// Attaches what hangs off the mainline: summaries, alternatives, source
// material, and side stories, which are anchored to the closest earlier entry.
func appendRelatedNodes(timeline *AnimeWatchOrderTimeline, relations []AniListRelation, mainIDs map[uint64]bool) {
	added := make(map[uint64]bool)
	// Alternatives and spin-offs take precedence over any other label, so they
	// claim their node before the looser side-story/source matching runs.
	for _, rel := range relations {
		if !mainIDs[rel.FromID] || mainIDs[rel.Node.ID] || added[rel.Node.ID] {
			continue
		}
		if rel.RelationType == anilist.MediaRelationAlternative || rel.RelationType == anilist.MediaRelationSpinOff {
			added[rel.Node.ID] = true
			timeline.Alternatives = append(timeline.Alternatives, rel.Node)
		}
	}

	for _, rel := range relations {
		node := rel.Node
		if !mainIDs[rel.FromID] || mainIDs[node.ID] || added[node.ID] {
			continue
		}
		added[node.ID] = true

		switch {
		case rel.RelationType == anilist.MediaRelationSummary:
			timeline.Summaries = append(timeline.Summaries, node)
		case node.IsReadingFormat():
			if rel.RelationType == anilist.MediaRelationAdaptation || rel.RelationType == anilist.MediaRelationSource ||
				rel.RelationType == anilist.MediaRelationSideStory {
				timeline.ReadingSources = append(timeline.ReadingSources, node)
			}
		case rel.RelationType == anilist.MediaRelationSideStory || rel.RelationType == anilist.MediaRelationParent ||
			((rel.RelationType != anilist.MediaRelationCharacter && rel.RelationType != LegacyAniListRelationChild) &&
				(node.Format == anilist.MediaFormatOva || node.Format == anilist.MediaFormatSpecial)):
			timeline.SideStories = append(timeline.SideStories, node)
			timeline.SideStoryAnchorByID[node.ID] = sideStoryAnchor(timeline.MainStoryline, node, rel.FromID)
		}
	}
}

func sideStoryAnchor(mainStoryline []WatchOrderNode, node WatchOrderNode, anchorID uint64) uint64 {
	if node.StartDate == "" {
		return anchorID
	}
	var nearestPriorDate string
	for _, mainline := range mainStoryline {
		if mainline.StartDate == "" || mainline.StartDate > node.StartDate {
			continue
		}
		if nearestPriorDate == "" || mainline.StartDate > nearestPriorDate {
			nearestPriorDate = mainline.StartDate
			anchorID = mainline.ID
		}
	}
	return anchorID
}

func relationNeighbor(rel AniListRelation, id uint64) (uint64, bool) {
	switch id {
	case rel.FromID:
		return rel.Node.ID, true
	case rel.Node.ID:
		return rel.FromID, true
	default:
		return 0, false
	}
}

// A relation's type describes Node relative to From, so id can sit on either
// end: a PREQUEL edge into id makes id the sequel of FromID, and a SEQUEL edge
// into id makes it the prequel.
func predecessorOf(id uint64, relations []AniListRelation, mainIDs map[uint64]bool) uint64 {
	for _, rel := range relations {
		if rel.RelationType == anilist.MediaRelationPrequel && rel.FromID == id && mainIDs[rel.Node.ID] {
			return rel.Node.ID
		}
		if rel.RelationType == anilist.MediaRelationSequel && rel.Node.ID == id && mainIDs[rel.FromID] {
			return rel.FromID
		}
	}
	return 0
}

func successorsOf(id uint64, relations []AniListRelation, mainIDs map[uint64]bool) []uint64 {
	var ids []uint64
	for _, rel := range relations {
		if rel.RelationType == anilist.MediaRelationSequel && rel.FromID == id && mainIDs[rel.Node.ID] {
			ids = append(ids, rel.Node.ID)
		} else if rel.RelationType == anilist.MediaRelationPrequel && rel.Node.ID == id && mainIDs[rel.FromID] {
			ids = append(ids, rel.FromID)
		}
	}
	return ids
}

type fetchedSectionInfo struct {
	section  WatchOrderSection
	anchorID uint64
}

func LastWatchedMarkedAt(item *core.MediaItem) time.Time {
	if item == nil {
		return time.Time{}
	}
	var latest time.Time
	for _, candidate := range []*time.Time{item.ProgressUpdatedAt, item.CompletedAt, item.LastWatchedAt} {
		if candidate != nil && candidate.After(latest) {
			latest = *candidate
		}
	}
	// A progress mark with no playback timestamp still dates the user's last
	// action on the item.
	markedProgressWithoutPlayback := latest.IsZero() && item.HasWatchedUnits() &&
		item.UpdatedAt != nil
	if markedProgressWithoutPlayback {
		latest = *item.UpdatedAt
	}
	return latest.UTC()
}

// Reading rows never carry NEW; an old row AniList just revealed is not new.
func entryIsNewAfterMark(node WatchOrderNode, markedAt time.Time) bool {
	if markedAt.IsZero() || node.IsReadingFormat() {
		return false
	}
	start := strings.TrimSpace(node.StartDate)
	if start != "" {
		return start > markedAt.UTC().Format(time.DateOnly)
	}
	// An announced season has no date yet, but it is by definition still ahead.
	return node.Status == anilist.MediaStatusNotYetReleased
}

// True for the half the owner item does not cover.
func watchOrderIsOtherSide(entry WatchOrderStoredEntry, owner *core.MediaItem) bool {
	if owner == nil {
		return false
	}
	rowReading := entry.Section == WatchOrderSectionReading
	ownerReading := owner.IsReadingOwner()
	return rowReading != ownerReading
}

// Mirrors MediaItem::isCompleted; a stale completion mark does not count.
func watchOrderOwnerFinished(owner *core.MediaItem) bool {
	if owner == nil {
		return false
	}
	if owner.IsTV() && owner.HasUnitCount() && owner.Progress != nil {
		return *owner.Progress >= *owner.TotalUnits
	}
	return owner.IsCompleted()
}

func MergeWatchOrderTimeline(timeline AnimeWatchOrderTimeline, stored WatchOrderRecord, markedAt time.Time) (WatchOrderRecord, []WatchOrderStoredEntry) {
	fetched, sections := fetchedSections(timeline)

	merged := stored
	merged.AniListID = FlexUint64(timeline.Selected.ID)
	merged.Overrides = stored.Overrides

	emitted := make(map[uint64]bool, len(stored.Items))
	merged.Items = carryStoredEntries(stored, fetched, sections, markedAt, emitted)
	var addedMainEntries []WatchOrderStoredEntry
	merged.Items, addedMainEntries = insertFetchedEntries(merged.Items, emitted, fetched, sections,
		len(stored.Items) > 0, markedAt)
	applyEntryOverrides(&merged)

	return merged, addedMainEntries
}

// fetchedSections indexes a walked graph by node id, remembering the section
// each node belongs to and, for side stories, the mainline row it hangs off.
func fetchedSections(timeline AnimeWatchOrderTimeline) (map[uint64]WatchOrderNode, map[uint64]fetchedSectionInfo) {
	fetched := make(map[uint64]WatchOrderNode)
	sections := make(map[uint64]fetchedSectionInfo)

	collect := func(nodes []WatchOrderNode, sec WatchOrderSection, anchors map[uint64]uint64) {
		for _, n := range nodes {
			fetched[n.ID] = n
			var aID uint64
			if anchors != nil {
				aID = anchors[n.ID]
			}
			sections[n.ID] = fetchedSectionInfo{section: sec, anchorID: aID}
		}
	}

	collect(timeline.MainStoryline, WatchOrderSectionMain, nil)
	collect(timeline.SideStories, WatchOrderSectionSideStory, timeline.SideStoryAnchorByID)
	collect(timeline.Alternatives, WatchOrderSectionAlternative, nil)
	collect(timeline.Summaries, WatchOrderSectionSummary, nil)
	collect(timeline.ReadingSources, WatchOrderSectionReading, nil)
	return fetched, sections
}

// carryStoredEntries refreshes the rows the graph still serves and keeps the
// rows it no longer does, as long as the user touched them. `emitted` records
// which node ids are already placed, so the caller adds only genuinely new ones.
func carryStoredEntries(stored WatchOrderRecord, fetched map[uint64]WatchOrderNode,
	sections map[uint64]fetchedSectionInfo, markedAt time.Time, emitted map[uint64]bool) []WatchOrderStoredEntry {
	items := make([]WatchOrderStoredEntry, 0, len(stored.Items))
	for _, entry := range stored.Items {
		id := uint64(entry.ID)
		if emitted[id] {
			continue
		}
		fNode, ok := fetched[id]
		if !ok {
			// A walk can come back without a row it used to have: a related node
			// 404s mid-traversal, AniList drops a relation, or the record names a
			// title the graph no longer reaches. Dropping the row would erase what
			// only this file holds -- the Seen mark, the link pin, or a hand-ordered
			// position -- so a row the user touched survives the refresh.
			if watchOrderEntryHasUserState(entry, stored.Overrides) || stored.ManualOrder {
				items = append(items, entry)
				emitted[id] = true
			}
			continue
		}
		secInfo := sections[id]
		// A flag saved before the mark (or on a reading row) is no longer news.
		isNew := entry.IsNew && entryIsNewAfterMark(fNode, markedAt)
		updatedEntry := EntryFromNode(fNode, secInfo.section, secInfo.anchorID, isNew, entry.LinkedWatchlistID)
		updatedEntry.Seen = entry.Seen
		items = append(items, updatedEntry)
		emitted[id] = true
	}
	return items
}

// insertFetchedEntries places nodes the record has never held in franchise
// order, and reports the mainline rows that are new to the user.
func insertFetchedEntries(items []WatchOrderStoredEntry, emitted map[uint64]bool,
	fetched map[uint64]WatchOrderNode, sections map[uint64]fetchedSectionInfo,
	hasExisting bool, markedAt time.Time) ([]WatchOrderStoredEntry, []WatchOrderStoredEntry) {
	var additions []WatchOrderNode
	for id, node := range fetched {
		if !emitted[id] {
			additions = append(additions, node)
		}
	}
	slices.SortFunc(additions, CompareNodes)

	var addedMainEntries []WatchOrderStoredEntry
	for _, node := range additions {
		secInfo := sections[node.ID]
		isNew := hasExisting && entryIsNewAfterMark(node, markedAt)
		newEntry := EntryFromNode(node, secInfo.section, secInfo.anchorID, isNew, "")
		insertAt := len(items)
		for i, existing := range items {
			if CompareNodes(existing.ToNode(), node) > 0 {
				insertAt = i
				break
			}
		}
		items = slices.Insert(items, insertAt, newEntry)

		if secInfo.section == WatchOrderSectionMain && isNew {
			addedMainEntries = append(addedMainEntries, newEntry)
		}
	}
	return items, addedMainEntries
}

// A hand-set format or section outlives a refresh that disagrees with it.
func applyEntryOverrides(record *WatchOrderRecord) {
	for i := range record.Items {
		id := uint64(record.Items[i].ID)
		if format, ok := record.entryOverride(id, WatchOrderOverrideFieldFormat); ok && format != "" {
			record.Items[i].Format = anilist.MediaFormat(strings.ToUpper(strings.TrimSpace(format)))
		}
		if section, ok := record.entryOverride(id, WatchOrderOverrideFieldSection); ok && section != "" {
			record.Items[i].Section = WatchOrderSection(section)
		}
	}
}
