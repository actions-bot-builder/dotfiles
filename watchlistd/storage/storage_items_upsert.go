// Create-or-update from an API payload, including implicit progress.

package storage

import (
	"context"
	"fmt"
	"log/slog"
	"strings"
	"time"

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	"github.com/samber/lo"
)

func AddOrUpdateItem(ctx context.Context, p core.CreateItemPayload) bool {
	ok, _ := AddOrUpdateItemWithRefresh(ctx, p, true)
	return ok
}

func AddOrUpdateItemWithRefresh(ctx context.Context, p core.CreateItemPayload, refreshMetadata bool) (bool, bool) {
	cid := core.CleanID(p.ID)

	unlock, ok := core.LockStorageFiles()
	if !ok {
		return false, false
	}
	if !PrepareItemMutationLocked(cid) {
		unlock()
		return false, false
	}
	item, wasTrashed, err := loadUpsertTargetLocked(ctx, cid)
	if err != nil {
		slog.Error("Failed to load item before upsert", "id", cid, "error", err)
		unlock()
		return false, false
	}
	createdNew := item == nil
	mediaType := p.Type
	if mediaType == "" {
		mediaType = core.MediaTypeTV
	}
	completed := p.Completed != nil && *p.Completed
	completedAt := completedAtFromPayload(p)
	implicitProgress := createdNew && completed && p.Progress == nil && mediaType == core.MediaTypeTV
	if item == nil {
		item, ok = newItemFromPayloadLocked(cid, p, mediaType, completedAt)
	} else {
		ok = mergePayloadIntoItem(cid, item, p, completedAt)
	}
	if !ok {
		unlock()
		return false, false
	}
	if item == nil {
		slog.Error("Failed to build item during upsert", "id", cid)
		unlock()
		return false, false
	}

	core.NormalizeMediaItem(item)
	var clearManual []core.MediaItemJSONField
	if !createdNew {
		if p.Synopsis != nil {
			clearManual = append(clearManual, core.MediaSynopsisField)
		}
		if p.TotalUnits != nil {
			clearManual = append(clearManual, core.MediaTotalUnitsField)
		}
	}
	if err := saveItemLockedWithManualMetadataClears(*item, "", "", nil, clearManual); err != nil {
		slog.Error("Failed to save item", "id", cid, "error", err)
		unlock()
		return false, false
	}
	if wasTrashed {
		if err := appendWatchlistEvent(core.EventItemRestored, cid, nil); err != nil {
			slog.Error("Failed to append restore event for updated trashed item", "id", cid, "error", err)
			unlock()
			return false, false
		}
	}
	// The sidecar is laid over the journal on every load, so a provider field an
	// upsert wrote has to reach it too or the next reload reverts the upsert.
	if !createdNew && (p.Synopsis != nil || p.Genres != nil || p.TotalUnits != nil) &&
		derivedMetadataTracked(*item) {
		if err := syncDerivedMetadataLocked(*item); err != nil {
			unlock()
			return false, false
		}
	}
	unlock()

	if refreshMetadata && item.IsTV() && !refreshUpsertedShow(ctx, cid, *item, implicitProgress) {
		return false, false
	}
	return true, implicitProgress
}

// loadUpsertTargetLocked returns the active item, or the trashed one an add
// brings back, and whether that trash row was used.
func loadUpsertTargetLocked(ctx context.Context, cid string) (*core.MediaItem, bool, error) {
	item, err := getItemLockedWithError(cid)
	if err != nil {
		return nil, false, err
	}
	if item != nil {
		return item, false, nil
	}
	store := core.CurrentEventStore()
	if store == nil {
		return nil, false, ErrEventStoreNotConfigured
	}
	trashed, exists, err := store.LoadTrashItem(ctx, cid)
	if err != nil {
		return nil, false, fmt.Errorf("load trashed item before adding %q: %w", cid, err)
	}
	if !exists {
		return nil, false, nil
	}
	if trashed == nil {
		return nil, false, fmt.Errorf("load trashed item before adding %q: store returned no item", cid)
	}
	return trashed, true, nil
}

// completedAtFromPayload keeps a client-supplied watch date, including one that
// accompanies an import, and falls back to now for a plain "completed" flag.
func completedAtFromPayload(p core.CreateItemPayload) *time.Time {
	if p.Completed == nil || !*p.Completed {
		return nil
	}
	if p.CompletedAt != nil && !p.CompletedAt.IsZero() {
		completedAt := p.CompletedAt.UTC()
		return &completedAt
	}
	now := time.Now().UTC()
	return &now
}

// setIgnoredFlagLocked mirrors the ignored list, which is event-sourced apart
// from the item flag. nil means the payload did not mention it.
func setIgnoredFlagLocked(cid string, isIgnored *bool) bool {
	if isIgnored == nil {
		return true
	}
	if *isIgnored {
		return addIgnoredLocked(cid)
	}
	return removeIgnoredLocked(cid)
}

func newItemFromPayloadLocked(cid string, p core.CreateItemPayload, mediaType core.MediaType, completedAt *time.Time) (*core.MediaItem, bool) {
	// A purged id keeps a tombstone in the ignored list; re-adding it inherits
	// the flag rather than resurrecting the title as unignored.
	isIgnored := p.IsIgnored
	if isIgnored == nil && isIgnoredLocked(cid) {
		isIgnored = lo.ToPtr(true)
	}
	if !setIgnoredFlagLocked(cid, isIgnored) {
		return nil, false
	}
	item := &core.MediaItem{
		ID:          cid,
		Type:        mediaType,
		Title:       strings.TrimSpace(p.Title),
		Creator:     core.ClonePointer(p.Creator),
		AddedAt:     time.Now().UTC(),
		ReleaseDate: core.ClonePointer(p.ReleaseDate),
		IsBacklog:   p.IsBacklog,
		IsIgnored:   isIgnored,
		CompletedAt: completedAt,
		Progress:    core.ClonePointer(p.Progress),
		TotalUnits:  core.ClonePointer(p.TotalUnits),
		UnitName:    core.ClonePointer(p.UnitName),
		Notes:       core.TrimmedPointer(p.Notes),
		Tags:        core.CloneStringSlice(p.Tags),
		Genres:      core.CloneStringSlice(p.Genres),
		Synopsis:    core.CleanedPointer(p.Synopsis, core.CleanHTMLSummary),
		CoverURL:    core.ClonePointer(p.CoverURL),
	}
	// Marking a show watched without naming a season still has to leave the
	// viewer somewhere: TV starts at season one, everything else at zero.
	if mediaType == core.MediaTypeTV && completedAt != nil && (item.Progress == nil || *item.Progress == 0) {
		defaultProgress := uint32(1)
		item.Progress = &defaultProgress
	}
	return item, true
}

// mergePayloadIntoItem applies a re-add over the stored item. Absent fields stay
// untouched so reopening the add dialog cannot clear notes, tags or a collection.
func mergePayloadIntoItem(cid string, item *core.MediaItem, p core.CreateItemPayload, completedAt *time.Time) bool {
	if title := strings.TrimSpace(p.Title); title != "" {
		item.Title = title
	}
	if p.Creator != nil {
		item.Creator = core.ClonePointer(p.Creator)
	}
	if p.ReleaseDate != nil {
		item.ReleaseDate = core.ClonePointer(p.ReleaseDate)
	}
	if p.UnitName != nil {
		item.UnitName = core.ClonePointer(p.UnitName)
	}
	if p.TotalUnits != nil {
		item.TotalUnits = core.ClonePointer(p.TotalUnits)
	}
	if p.CoverURL != nil {
		item.CoverURL = core.ClonePointer(p.CoverURL)
	}
	mergePayloadProgress(item, p, completedAt)
	if p.Notes != nil {
		item.Notes = core.TrimmedPointer(p.Notes)
	}
	if p.Synopsis != nil {
		item.Synopsis = core.CleanedPointer(p.Synopsis, core.CleanHTMLSummary)
	}
	if p.Tags != nil {
		item.Tags = core.CloneStringSlice(p.Tags)
	}
	if p.Genres != nil {
		item.Genres = core.CloneStringSlice(p.Genres)
	}
	if p.IsBacklog != nil {
		item.IsBacklog = p.IsBacklog
	}
	if p.IsIgnored != nil {
		item.IsIgnored = p.IsIgnored
		return setIgnoredFlagLocked(cid, p.IsIgnored)
	}
	return true
}

func mergePayloadProgress(item *core.MediaItem, p core.CreateItemPayload, completedAt *time.Time) {
	switch {
	case p.Completed != nil && *p.Completed:
		item.CompletedAt = completedAt
		switch {
		case p.Progress != nil:
			item.Progress = core.ClonePointer(p.Progress)
		case item.TotalUnits != nil:
			item.Progress = core.ClonePointer(item.TotalUnits)
		case item.Progress == nil:
			progress := uint32(1)
			item.Progress = &progress
		}
	case p.Progress != nil && *p.Progress == 0:
		item.Progress = nil
		item.CompletedAt = nil
	case p.Progress != nil:
		item.Progress = core.ClonePointer(p.Progress)
		// Re-adding a finished title from the add dialog places it at the chosen
		// position and sends completed=false. Keeping the old mark left the item
		// completed at season one: IsCompleted trusts CompletedAt over progress,
		// and the date then outlived every later progress change. SetProgress
		// treats the same pair this way.
		if p.Completed != nil && !*p.Completed {
			item.CompletedAt = nil
		}
	}
}

var showMetadataRefresher func(context.Context, *core.MediaItem) bool

func SetShowMetadataRefresher(fn func(context.Context, *core.MediaItem) bool) {
	showMetadataRefresher = fn
}

// refreshUpsertedShow folds a TVMaze answer into the item just saved and reports
// false when persistence or pending-edit recovery fails, which the create must
// report instead of claiming its metadata and implicit progress were applied.
func refreshUpsertedShow(ctx context.Context, cid string, item core.MediaItem, implicitProgress bool) bool {
	slog.Debug("Querying TVMaze for show", "title", item.Title)
	before := core.CloneMediaItem(item)
	if showMetadataRefresher == nil || !showMetadataRefresher(ctx, &item) {
		return true
	}
	unlock, ok := core.LockStorageFiles()
	if !ok {
		return true
	}
	defer unlock()
	if !PrepareItemMutationLocked(cid) {
		return false
	}
	fresh, err := getItemLockedWithError(cid)
	if err != nil {
		slog.Error("Failed to load upserted item after metadata refresh", "id", cid, "error", err)
		return false
	}
	if fresh == nil {
		return true
	}
	if MergeTVMazeMetadata(fresh, before, item) {
		if err := journalReopenedProgressLocked(*fresh); err != nil {
			slog.Error("Failed to journal reopened show progress", "id", cid, "error", err)
		}
	}
	// Sidecar only; journaling derived data lets a stale sidecar downgrade it.
	if err := syncDerivedMetadataLocked(*fresh); err != nil {
		return false
	}
	if implicitProgress {
		if _, err := applyImplicitProgressLocked(cid); err != nil {
			slog.Error("Failed to apply implicit progress after TVMaze refresh", "id", cid, "error", err)
			return false
		}
	}
	return true
}
