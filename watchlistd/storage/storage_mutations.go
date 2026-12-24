// Locked item mutations: progress, season marks and custom order.

package storage

import (
	"context"
	"encoding/json/jsontext"
	"encoding/json/v2"
	"errors"
	"fmt"
	"log/slog"
	"slices"
	"sort"
	"strings"
	"time"

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	"github.com/samber/lo"
)

func applyImplicitProgressLocked(cid string) (bool, error) {
	item, err := getItemLockedWithError(cid)
	if err != nil {
		slog.Error("Failed to load item before applying implicit progress", "id", cid, "error", err)
		return false, err
	}
	if item == nil || item.CompletedAt == nil {
		return false, nil
	}
	if item.Progress != nil && *item.Progress > 1 {
		return false, nil
	}
	target := uint32(1)
	if item.HasUnitCount() {
		target = *item.TotalUnits
	}
	if item.Progress != nil && *item.Progress == target &&
		item.PremiereStartedSeason == nil && item.PremiereStartedDate == nil {
		return true, nil
	}
	item.Progress = &target
	item.PremiereStartedSeason = nil
	item.PremiereStartedDate = nil
	if err := saveItemLocked(*item); err != nil {
		slog.Error("Failed to save implicit progress after TVMaze refresh", "id", cid, "error", err)
		return false, err
	}
	if err := syncDerivedMetadataLocked(*item); err != nil {
		return false, err
	}
	return true, nil
}

func ApplyImplicitProgress(id string) (bool, error) {
	return core.WithStorageLockErr(func() (bool, error) {
		if !PrepareItemMutationLocked(id) {
			return false, errors.New("could not recover the pending edit before writing")
		}
		return applyImplicitProgressLocked(core.CleanID(id))
	})
}

// refreshMutationCache replays peer events before a mutation, but only when the
// disk changed since the cache was built: a progress tick must not replay the
// whole library.
func RefreshMutationCache() {
	store := core.CurrentEventStore()
	if refresher, ok := store.(interface{ RefreshCache() }); ok {
		refresher.RefreshCache()
		return
	}
	if invalidator, ok := store.(interface{ InvalidateCache() }); ok {
		invalidator.InvalidateCache()
	}
}

func PrepareItemMutationLocked(id string) bool {
	// A Git sync can import peer events before the daemon gets its refresh
	// notification. Read the disk generation under the root lock.
	RefreshMutationCache()
	if err := RecoverPendingPatchLocked(); err != nil {
		slog.Error("Failed to recover pending patch before mutation", "id", id, "error", err)
		return false
	}
	return true
}

// errItemNotFound separates a mutation that named no active item from one the
// store failed to write. A handler has to answer the two differently: a client
// treats 4xx as a definitive refusal and drops the edit, so a storage failure
// reported as 404 loses the change instead of getting it retried.
var ErrItemNotFound = errors.New("watchlist item was not found")

func mutateItemErr(id string, eventType core.EventType, mutate func(item *core.MediaItem) (core.EventPayloadData, error)) error {
	cid, valid := core.CleanMediaID(id)
	if !valid {
		return ErrItemNotFound
	}
	unlock, ok := core.LockStorageFiles()
	if !ok {
		return core.ErrStorageUnlocked
	}
	defer unlock()
	if !PrepareItemMutationLocked(cid) {
		return errors.New("could not recover the pending edit before writing")
	}
	item, err := getItemLockedWithError(cid)
	if err != nil {
		return err
	}
	if item == nil {
		return ErrItemNotFound
	}

	payload, err := mutate(item)
	if err != nil {
		return err
	}

	if eventType != "" {
		if err := appendWatchlistEvent(eventType, cid, payload); err != nil {
			return err
		}
	} else if err := saveItemLocked(*item); err != nil {
		return err
	}

	// Only progress feeds the sidecar, and only for a title the sidecar already
	// describes: mirroring notes/tags would overwrite them with derived genre
	// fallbacks, and inventing an entry for a book or film would let TVMaze's
	// season fields apply to a medium the provider does not describe.
	if eventType == core.EventItemProgressSet && derivedMetadataTracked(*item) {
		if err := syncDerivedMetadataLocked(*item); err != nil {
			return err
		}
	}
	return nil
}

func SetSeasonProgress(id string, season uint32, watched bool) error {
	return mutateItemErr(id, core.EventItemProgressSet, SeasonProgressMutation(season, watched))
}

func SeasonProgressMutation(season uint32, watched bool) func(*core.MediaItem) (core.EventPayloadData, error) {
	return func(item *core.MediaItem) (core.EventPayloadData, error) {
		current := lo.FromPtr(item.Progress)
		mark := core.SeasonMark{Unit: season, Watched: watched, Total: lo.FromPtr(item.TotalUnits)}
		progress := mark.ProgressAfter(current)
		changed := current != progress
		if changed {
			item.Progress = lo.EmptyableToPtr(progress)
		}
		// Completion follows the resulting progress, so un-watching the last
		// season clears the old completion mark.
		completed := item.HasUnitCount() && progress >= *item.TotalUnits
		markedAt := time.Now().UTC()
		item.ProgressUpdatedAt = &markedAt
		if completed {
			// A retry of the same season toggle keeps the original completion
			// time; only a newly reached completion gets a fresh stamp.
			if changed || item.CompletedAt == nil {
				item.CompletedAt = &markedAt
			}
		} else {
			item.CompletedAt = nil
		}

		payload := make(core.EventPayloadData, 4)
		encodedMark, err := json.Marshal(mark)
		if err != nil {
			return nil, err
		}
		payload[core.EventSeasonMarkKey] = encodedMark
		if changed {
			item.PremiereStartedSeason = nil
			item.PremiereStartedDate = nil
			payload[core.EventPremiereSeasonKey] = core.JsonNullValue
			payload[core.EventPremiereDateKey] = core.JsonNullValue
		}
		putProgressPayload(payload, item.Progress)
		payload[core.EventCompletedKey] = core.JsonBool(completed)
		if completed && item.CompletedAt != nil {
			completedAt, err := json.Marshal(*item.CompletedAt)
			if err != nil {
				return nil, err
			}
			payload[core.EventCompletedAtKey] = completedAt
		}
		return payload, nil
	}
}

func SetProgress(id string, p core.SetProgressPayload) error {
	return mutateItemErr(id, core.EventItemProgressSet, ProgressMutation(p))
}

// putProgressPayload records progress as a number, or null when cleared. The
// field is always present because journal replay reads it positionally.
func putProgressPayload(payload core.EventPayloadData, progress *uint32) {
	if progress == nil {
		payload[core.EventProgressKey] = core.JsonNullValue
		return
	}
	payload[core.EventProgressKey] = core.JsonNumber(*progress)
}

func ProgressMutation(p core.SetProgressPayload) func(*core.MediaItem) (core.EventPayloadData, error) {
	return func(item *core.MediaItem) (core.EventPayloadData, error) {
		item.PremiereStartedSeason = nil
		item.PremiereStartedDate = nil
		completed := p.Completed != nil && *p.Completed
		markedAt := time.Now().UTC()
		item.ProgressUpdatedAt = &markedAt
		if p.Progress != nil && !completed && *p.Progress == 0 {
			item.Progress = nil
			item.CompletedAt = nil
			return core.EventPayloadData{
				core.EventProgressKey:       core.JsonNullValue,
				core.EventCompletedKey:      jsontext.Value("false"),
				core.EventPremiereSeasonKey: core.JsonNullValue,
				core.EventPremiereDateKey:   core.JsonNullValue,
			}, nil
		}
		previousProgress := item.Progress
		var previousProgressValue uint32
		hasPreviousProgress := previousProgress != nil
		if hasPreviousProgress {
			previousProgressValue = *previousProgress
		}
		if p.Progress != nil {
			item.Progress = core.ClonePointer(p.Progress)
		}
		if completed {
			now := time.Now().UTC()
			unchangedTarget := p.Progress == nil || (hasPreviousProgress && *p.Progress == previousProgressValue)
			preserveCompletion := item.CompletedAt != nil && !item.CompletedAt.IsZero() && unchangedTarget
			switch {
			case p.CompletedAt != nil && !p.CompletedAt.IsZero():
				now = *p.CompletedAt
			case preserveCompletion:
				now = *item.CompletedAt
			}
			item.CompletedAt = &now
			if item.Progress == nil && item.TotalUnits != nil {
				item.Progress = core.ClonePointer(item.TotalUnits)
			}
		} else if p.Completed != nil {
			item.CompletedAt = nil
		}
		payload := make(core.EventPayloadData)
		putProgressPayload(payload, item.Progress)
		if item.CompletedAt != nil {
			completedAt, err := json.Marshal(*item.CompletedAt)
			if err != nil {
				return nil, err
			}
			payload[core.EventCompletedAtKey] = completedAt
			payload[core.EventCompletedKey] = jsontext.Value("true")
		} else if p.Completed != nil {
			payload[core.EventCompletedKey] = jsontext.Value("false")
		}
		// The premiere pin cleared above is part of this event: a journal that
		// cannot replay it brings the pin back on the next rebuild.
		payload[core.EventPremiereSeasonKey] = core.JsonNullValue
		payload[core.EventPremiereDateKey] = core.JsonNullValue
		return payload, nil
	}
}

func ClearProgress(id string) error {
	return SetProgress(id, core.SetProgressPayload{Progress: lo.ToPtr(uint32(0))})
}

// journalReopenedProgressLocked records the progress drop a provider reopen
// implies. The item upsert never carries progress, so without this event the
// reopen would only exist in memory and vanish on the next journal replay.
// Callers hold the storage lock.
func journalReopenedProgressLocked(item core.MediaItem) error {
	payload := core.EventPayloadData{core.EventCompletedKey: jsontext.Value("false")}
	putProgressPayload(payload, item.Progress)
	return appendWatchlistEvent(core.EventItemProgressSet, item.ID, payload)
}

func UpdateNotes(id string, p core.UpdateNotesPayload) error {
	return mutateItemErr(id, "", func(item *core.MediaItem) (core.EventPayloadData, error) {
		item.Notes = lo.EmptyableToPtr(strings.TrimSpace(p.Notes))
		return nil, nil
	})
}

func UpdateTags(id string, p core.UpdateTagsPayload) error {
	cid, valid := core.CleanMediaID(id)
	if !valid {
		return ErrItemNotFound
	}
	// The tag edit and the suppression decision it implies are one user action:
	// keep them under the storage lock and fail rather than claim success while
	// the sidecar still lists a tag the user removed.
	unlock, ok := core.LockStorageFiles()
	if !ok {
		return core.ErrStorageUnlocked
	}
	defer unlock()
	if !PrepareItemMutationLocked(cid) {
		return errors.New("could not recover the pending edit before writing")
	}
	item, err := getItemLockedWithError(cid)
	if err != nil {
		return fmt.Errorf("load item before updating tags: %w", err)
	}
	if item == nil {
		return ErrItemNotFound
	}
	previous := core.CloneStringSlice(item.Tags)
	var updated *[]string
	if len(p.Tags) > 0 {
		updated = core.CloneStringSlice(&p.Tags)
	}
	var tagSuppressions *[]string
	if planner, ok := core.CurrentEventStore().(interface {
		TagOverridesAfter(context.Context, string, *[]string, *[]string) ([]string, error)
	}); ok {
		suppressed, err := planner.TagOverridesAfter(context.Background(), cid, previous, updated)
		if err != nil {
			return fmt.Errorf("calculate tag overrides: %w", err)
		}
		if !core.EqualTagSlices(previous, updated) {
			tagSuppressions = &suppressed
		}
	}
	if len(p.Tags) == 0 {
		item.Tags = nil
	} else {
		item.Tags = &p.Tags
	}
	if err := saveItemLockedWithEffects(*item, "", "", tagSuppressions); err != nil {
		item.Tags = previous
		return err
	}
	if tagSuppressions != nil {
		if err := syncTagSuppressionsFromState(core.CurrentEventStore(), cid); err != nil {
			return fmt.Errorf("reconcile tag overrides after event append: %w", err)
		}
	}
	return nil
}

func SetBacklog(id string, p core.UpdateBacklogPayload) error {
	return mutateItemErr(id, core.EventItemBacklogSet, func(item *core.MediaItem) (core.EventPayloadData, error) {
		isBL := p.Backlog != nil && *p.Backlog
		if isBL {
			item.IsBacklog = lo.ToPtr(true)
		} else {
			item.IsBacklog = nil
		}
		return core.EventPayloadData{core.EventBacklogKey: core.JsonBool(isBL)}, nil
	})
}

func addIgnoredLocked(cid string) bool {
	if !PrepareItemMutationLocked(cid) {
		return false
	}
	item, err := getItemLockedWithError(cid)
	if err != nil {
		slog.Error("Failed to load item before updating ignored state", "id", cid, "error", err)
		return false
	}
	ids := loadIgnoredLocked()
	if !slices.Contains(ids, cid) {
		ids = append(ids, cid)
		sort.Strings(ids)
		if err := saveIgnoredLocked(ids); err != nil {
			slog.Error("Failed to save ignored list", "id", cid, "error", err)
			return false
		}
	}

	return setItemIgnoredLocked(cid, item, true)
}

// setItemIgnoredLocked flags the item after the ignored list was saved. The
// list write already succeeded, so a per-item failure only logs; a nil and a
// false flag both mean "not ignored".
func setItemIgnoredLocked(cid string, item *core.MediaItem, ignored bool) bool {
	if item == nil || lo.FromPtr(item.IsIgnored) == ignored {
		return true
	}
	if ignored {
		item.IsIgnored = lo.ToPtr(true)
	} else {
		item.IsIgnored = nil
	}
	if err := saveItemLocked(*item); err != nil {
		slog.Error("Failed to update ignored item state", "id", cid, "error", err)
		return false
	}
	return true
}

func AddIgnored(id string) bool {
	cid, valid := core.CleanMediaID(id)
	if !valid {
		return false
	}
	return core.WithStorageLock(func() bool { return addIgnoredLocked(cid) })
}

func removeIgnoredLocked(cid string) bool {
	if !PrepareItemMutationLocked(cid) {
		return false
	}
	item, err := getItemLockedWithError(cid)
	if err != nil {
		slog.Error("Failed to load item before updating ignored state", "id", cid, "error", err)
		return false
	}
	if err := saveIgnoredLocked(lo.Without(loadIgnoredLocked(), cid)); err != nil {
		slog.Error("Failed to save ignored list", "id", cid, "error", err)
		return false
	}

	return setItemIgnoredLocked(cid, item, false)
}

func RemoveIgnored(id string) bool {
	cid, valid := core.CleanMediaID(id)
	if !valid {
		return false
	}
	return core.WithStorageLock(func() bool { return removeIgnoredLocked(cid) })
}

func loadCustomOrderLocked() ([]string, error) {
	var order []string
	if err := ViewEventState(func(state core.WatchlistState, _ string) {
		order = slices.Clone(state.CustomOrder)
	}); err != nil {
		return nil, err
	}
	return order, nil
}

func normalizeCustomOrder(order []string) []string {
	return lo.Uniq(lo.FilterMap(order, func(raw string, _ int) (string, bool) {
		id := core.CleanID(raw)
		return id, core.MediaIDPattern.MatchString(id)
	}))
}

func LoadCustomOrder() ([]string, error) {
	return core.WithStorageLockErr(loadCustomOrderLocked)
}

func SetCustomOrder(order []string) error {
	_, err := core.WithStorageLockErr(func() (struct{}, error) {
		payload, err := eventPayload(core.EventOrderKey, normalizeCustomOrder(order))
		if err != nil {
			return struct{}{}, err
		}
		return struct{}{}, appendWatchlistEvent(core.EventCustomOrderSet, "", payload)
	})
	return err
}

// Recomputed only on state reload, so polling clients never re-hash the watchlist.
func GetRevision() (string, error) {
	return core.WithStorageLockErr(func() (string, error) {
		store := core.CurrentEventStore()
		if store == nil {
			return "", ErrEventStoreNotConfigured
		}
		return store.Revision(context.Background())
	})
}

func isIgnoredLocked(cid string) bool {
	store := core.CurrentEventStore()
	if store == nil {
		slog.Error("Watchlist event store is not configured")
		return false
	}
	ignored, err := store.IsIgnored(context.Background(), cid)
	if err != nil {
		slog.Error("Failed to load ignored watchlist state", "id", cid, "error", err)
	}
	return ignored
}

func IsIgnored(id string) bool {
	cid := core.CleanID(id)
	if cid == "" {
		return false
	}
	return core.WithStorageLock(func() bool { return isIgnoredLocked(cid) })
}

func FullyIgnoreItem(id string) bool {
	cid := core.CleanID(id)
	if cid == "" {
		return false
	}
	return core.WithStorageLock(func() bool {
		if !PrepareItemMutationLocked(cid) {
			return false
		}
		if err := appendWatchlistEvent(core.EventItemPurged, cid, nil); err != nil {
			return false
		}
		// The purge is committed. Forgetting the provider entry and the machine-local
		// fields follows it, so a later re-add of the id starts from its own metadata
		// instead of inheriting the erased title's seasons, collection and poster.
		if err := forgetDerivedMetadata(core.CurrentEventStore(), cid); err != nil {
			slog.Error("Failed to forget derived metadata of purged item", "id", cid, "error", err)
		}
		if err := forgetLocalStateItem(core.GetBaseDir(), cid); err != nil {
			slog.Error("Failed to forget local state of purged item", "id", cid, "error", err)
		}
		return true
	})
}

func GetUpdateIntervalDays() int {
	return 5
}

func GetFullScanIntervalDays() int {
	return 7
}
