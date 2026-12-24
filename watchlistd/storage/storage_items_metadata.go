// Merges provider and derived metadata into stored items.

package storage

import (
	"context"
	"errors"
	"fmt"
	"log/slog"
	"strings"

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	"github.com/samber/lo"
)

func providerFieldChanged[T comparable](before, refreshed *T) bool {
	if before == nil || refreshed == nil {
		return (before == nil) != (refreshed == nil)
	}
	return *before != *refreshed
}

// providerFieldNowFills reports a provider field the answer changed and now
// fills with non-blank text; a blank answer never clears a stored value.
func providerFieldNowFills(before, refreshed *string) bool {
	return providerFieldChanged(before, refreshed) &&
		refreshed != nil && strings.TrimSpace(*refreshed) != ""
}

// mergeTVMazeMetadata overlays the fields a TVMaze refresh actually changed onto
// the stored item and reports whether a newer air date reopened a completed
// show. `before` is the copy the request started from and `refreshed` the copy
// the refresh mutated: a field the refresh left alone is not written, because an
// AniList refresh or a client edit may have changed it while the request was in
// flight. The derived sidecar never carries progress, so the caller has to
// journal a reopen itself.
func MergeTVMazeMetadata(current *core.MediaItem, before, refreshed core.MediaItem) bool {
	if providerFieldChanged(before.TvmazeID, refreshed.TvmazeID) &&
		refreshed.TvmazeID != nil && *refreshed.TvmazeID > 0 {
		current.TvmazeID = core.ClonePointer(refreshed.TvmazeID)
	}
	if providerFieldNowFills(before.Status, refreshed.Status) {
		current.Status = core.ClonePointer(refreshed.Status)
	}
	if !core.EqualTagSlices(before.Genres, refreshed.Genres) &&
		refreshed.Genres != nil && len(*refreshed.Genres) > 0 {
		current.Genres = core.CloneStringSlice(refreshed.Genres)
	}
	// An anime's current season list can correct a stale higher count, but a
	// count the user has already watched must not disappear: a provider that
	// merges cours must not roll back past the seasons on the user's list.
	watched := lo.FromPtr(current.Progress)
	if refreshed.TotalUnits != nil && providerFieldChanged(before.TotalUnits, refreshed.TotalUnits) {
		storedSeasons := current.TotalUnits
		countOnlyGrew := storedSeasons != nil && *refreshed.TotalUnits >= *storedSeasons
		watchedEveryStoredSeason := storedSeasons != nil && core.IsAnimeTagged(*current) &&
			watched <= *refreshed.TotalUnits
		if storedSeasons == nil || countOnlyGrew || watchedEveryStoredSeason {
			current.TotalUnits = core.ClonePointer(refreshed.TotalUnits)
		}
	}
	if providerFieldChanged(before.NextReleaseUnit, refreshed.NextReleaseUnit) {
		current.NextReleaseUnit = core.ClonePointer(refreshed.NextReleaseUnit)
	}
	if providerFieldChanged(before.NextReleaseDate, refreshed.NextReleaseDate) {
		current.NextReleaseDate = core.ClonePointer(refreshed.NextReleaseDate)
	}
	premiereChanged := providerFieldChanged(before.PremiereStartedSeason, refreshed.PremiereStartedSeason) ||
		providerFieldChanged(before.PremiereStartedDate, refreshed.PremiereStartedDate)
	if premiereChanged && refreshed.PremiereStartedSeason != nil &&
		(refreshed.PremiereStartedDate != nil || current.PremiereStartedSeason == nil) {
		current.PremiereStartedSeason = core.ClonePointer(refreshed.PremiereStartedSeason)
		current.PremiereStartedDate = core.ClonePointer(refreshed.PremiereStartedDate)
	}
	if providerFieldNowFills(before.Synopsis, refreshed.Synopsis) {
		current.Synopsis = core.ClonePointer(refreshed.Synopsis)
	}
	if !providerFieldNowFills(before.LastAirDate, refreshed.LastAirDate) {
		return false
	}
	// Decide before the stored date moves: the reopen compares the newly aired
	// episode against the air date this item already holds.
	reopened := core.ReopenAfterNewEpisodes(current, *refreshed.LastAirDate)
	current.LastAirDate = core.ClonePointer(refreshed.LastAirDate)
	return reopened
}

// forgetDerivedMetadata drops the provider entry an id no longer describes (a
// purge or a medium change). The state change is already committed; a failure
// here only leaves stale provider data in the sidecar.
func forgetDerivedMetadata(store core.WatchlistStore, id string) error {
	if store == nil {
		return nil
	}
	return store.DeleteDerivedMetadata(context.Background(), id)
}

// syncDerivedMetadataLocked mirrors the item into the shared TVMaze sidecar.
// INVARIANT: a journal write that changes a field the sidecar carries has to
// reach it too, or the next load overlays the older sidecar value back over the
// journal and silently reverts the write. Use derivedMetadataTracked first for a
// write that is not the provider's own.
func syncDerivedMetadataLocked(item core.MediaItem) error {
	store := core.CurrentEventStore()
	if store == nil {
		return ErrEventStoreNotConfigured
	}
	if err := store.SaveDerivedMetadata(context.Background(), item); err != nil {
		slog.Error("Failed to sync TVMaze metadata sidecar", "id", item.ID, "error", err)
		return fmt.Errorf("sync TVMaze metadata sidecar for %s: %w", item.ID, err)
	}
	return nil
}

// derivedMetadataTracked reports whether the shared TVMaze sidecar holds an entry
// the next load will lay over the item. A show always has one (the provider owns
// its metadata); any other kind only when a provider-side write filed one, and
// creating one for a book or a movie would invent provider seasons and re-derive
// genre tags the user never asked for.
func derivedMetadataTracked(item core.MediaItem) bool {
	if item.IsTV() {
		return true
	}
	store := core.CurrentEventStore()
	if store == nil {
		return false
	}
	tracked, err := store.HasDerivedMetadata(context.Background(), item.ID)
	if err != nil {
		slog.Warn("Watchlist: failed to inspect the TVMaze metadata sidecar",
			"id", item.ID, "error", err)
		return false
	}
	return tracked
}

// Update only watch-order-owned fields on the current item under lock, preserving
// progress and notes changed while the network request was in flight.
func UpdateItemWatchOrderState(id string, mutate func(*core.MediaItem)) error {
	cid := core.CleanID(id)
	_, err := core.WithStorageLockErr(func() (struct{}, error) {
		if !PrepareItemMutationLocked(cid) {
			return struct{}{}, errors.New("could not recover the pending edit before writing")
		}
		current, err := getItemLockedWithError(cid)
		if err != nil {
			return struct{}{}, err
		}
		if current == nil {
			return struct{}{}, ErrItemNotFound
		}
		before := core.CloneMediaItem(*current)
		mutate(current)
		var clearManual []core.MediaItemJSONField
		if providerFieldChanged(before.TotalUnits, current.TotalUnits) {
			clearManual = append(clearManual, core.MediaTotalUnitsField)
		}
		if err := saveItemLockedWithManualMetadataClears(*current, "", "", nil, clearManual); err != nil {
			slog.Error("Failed to save watch order state", "id", cid, "error", err)
			return struct{}{}, fmt.Errorf("save watch order state %q: %w", cid, err)
		}
		if err := syncDerivedMetadataLocked(*current); err != nil {
			return struct{}{}, fmt.Errorf("sync watch-order state to derived metadata: %w", err)
		}
		return struct{}{}, nil
	})
	return err
}

// mergeWatchOrderRefreshState overlays the item fields the AniList watch-order
// refresh changed onto the stored item. `before` is the copy the request started
// from and `refreshed` the copy it mutated: a field the refresh left alone is
// not written, because the request can outlive a client edit, and a graph that
// came back without a season must not copy that snapshot's count or premiere
// pin back over one the client stored meanwhile.
func MergeWatchOrderRefreshState(current *core.MediaItem, before, refreshed core.MediaItem) {
	if providerFieldChanged(before.Status, refreshed.Status) {
		current.Status = core.ClonePointer(refreshed.Status)
	}
	if providerFieldChanged(before.TotalUnits, refreshed.TotalUnits) {
		// Progress is a floor, and the floor that counts is the stored one: a
		// season list that shrank mid-request must not leave the count under an
		// episode the user has already watched.
		current.TotalUnits = core.ClonePointer(refreshed.TotalUnits)
		if progress := lo.FromPtr(current.Progress); progress > lo.FromPtr(current.TotalUnits) {
			current.TotalUnits = lo.ToPtr(progress)
		}
	}
	// A date and the unit it belongs to are one decision, so they move together.
	if providerFieldChanged(before.NextReleaseDate, refreshed.NextReleaseDate) ||
		providerFieldChanged(before.NextReleaseUnit, refreshed.NextReleaseUnit) {
		current.NextReleaseDate = core.ClonePointer(refreshed.NextReleaseDate)
		current.NextReleaseUnit = core.ClonePointer(refreshed.NextReleaseUnit)
	}
	if providerFieldChanged(before.PremiereStartedSeason, refreshed.PremiereStartedSeason) ||
		providerFieldChanged(before.PremiereStartedDate, refreshed.PremiereStartedDate) {
		current.PremiereStartedSeason = core.ClonePointer(refreshed.PremiereStartedSeason)
		current.PremiereStartedDate = core.ClonePointer(refreshed.PremiereStartedDate)
	}
	if providerFieldChanged(before.TrackNextSeason, refreshed.TrackNextSeason) {
		current.TrackNextSeason = core.ClonePointer(refreshed.TrackNextSeason)
	}
	// An air date only moves forward: a pass that read an older episode than the
	// stored one must not rewind it.
	airDateMovedForward := refreshed.LastAirDate != nil &&
		(current.LastAirDate == nil || *refreshed.LastAirDate > *current.LastAirDate)
	if airDateMovedForward && providerFieldChanged(before.LastAirDate, refreshed.LastAirDate) {
		current.LastAirDate = core.ClonePointer(refreshed.LastAirDate)
	}
}

// updateItemTVMazeMetadata persists a refresh. `before` is the item as read
// before the provider call; only the fields the refresh changed relative to it
// are written, so a field another writer updated meanwhile survives.
func UpdateItemTVMazeMetadata(before, refreshed core.MediaItem) bool {
	return UpdateItemTVMazeMetadataForJob(context.Background(), before, refreshed)
}

func UpdateItemTVMazeMetadataForJob(ctx context.Context, before, refreshed core.MediaItem) bool {
	if err := core.CheckMasterPublication(ctx); err != nil {
		slog.Warn("Watchlist: TVMaze publication refused", "id", refreshed.ID, "error", err)
		return false
	}
	cid := core.CleanID(refreshed.ID)
	return core.WithStorageLock(func() bool {
		if !PrepareItemMutationLocked(cid) {
			return false
		}
		current, err := getItemLockedWithError(cid)
		if err != nil {
			slog.Error("Failed to load TVMaze item before persistence", "id", cid, "error", err)
			return false
		}
		if current == nil {
			return false
		}
		if err := core.CheckLocalMasterPublication(ctx); err != nil {
			slog.Warn("Watchlist: TVMaze publication refused", "id", cid, "error", err)
			return false
		}
		if MergeTVMazeMetadata(current, before, refreshed) {
			if err := journalReopenedProgressLocked(*current); err != nil {
				slog.Error("Failed to journal reopened show progress", "id", cid, "error", err)
				return false
			}
		}
		return syncDerivedMetadataLocked(*current) == nil
	})
}
