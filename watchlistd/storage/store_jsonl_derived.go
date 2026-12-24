// Derived TVMaze metadata and tag overrides, kept outside the journal.

package storage

import (
	"context"
	"encoding/json/jsontext"
	"encoding/json/v2"
	"errors"
	"fmt"
	"log/slog"
	"os"
	"path/filepath"
	"slices"
	"strings"
	"time"

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	"github.com/samber/lo"
)

type derivedShowMetadata struct {
	TvmazeID              *uint64    `json:"tvmaze_id,omitzero"`
	LatestSeason          *uint32    `json:"latest_season,omitzero"`
	NextAirDate           *string    `json:"next_air_date,omitzero"`
	NextAirSeason         *uint32    `json:"next_air_season,omitzero"`
	PremiereStartedSeason *uint32    `json:"premiere_started_season,omitzero"`
	PremiereStartedDate   *string    `json:"premiere_started_date,omitzero"`
	LastAirDate           *string    `json:"last_air_date,omitzero"`
	Status                *string    `json:"status,omitzero"`
	LastCheckedAt         *time.Time `json:"last_checked_at,omitzero"`
	// When a provider refresh actually changed metadata, not when it was polled.
	UpdatedAt *time.Time `json:"updated_at,omitzero"`
	Genres    *[]string  `json:"genres,omitzero"`
	GenreTags *[]string  `json:"genre_tags,omitzero"`
	// Genre tags the user removed by hand. A provider refresh must not add them
	// back, however often it re-derives the same genres.
	SuppressedTags []string `json:"suppressed_tags,omitzero"`
	Synopsis       *string  `json:"synopsis,omitzero"`
}

// A sidecar rewrite replaces or clears the fields derivedShowMetadata models
// and leaves every other member (a newer build's field) as found.
var derivedShowMetadataKeys = core.JsonFieldNames(derivedShowMetadata{})

func (store *JSONLStore) SaveDerivedMetadata(ctx context.Context, item core.MediaItem) error {
	document, id, release, err := store.beginDerivedEdit(ctx, item.ID)
	if err != nil {
		return err
	}
	defer release()
	if err := store.ensureStateLocked(ctx); err != nil {
		return err
	}
	if err := store.CachedState.ManualMetadata[id].Apply(&item); err != nil {
		return err
	}
	derived := derivedShowMetadataFromItem(item)
	// Tag overrides are a manual edit, not provider data: rebuilding the entry
	// from the item would forget them and resurrect the removed genres.
	derived.SuppressedTags = document.entries[id].SuppressedTags
	if suppressed, found := store.CachedState.TagSuppressions[id]; found {
		derived.SuppressedTags = slices.Clone(suppressed)
	}
	// Only changed metadata reaches this saver, so this is a real data change.
	updatedAt := time.Now().UTC()
	derived.UpdatedAt = &updatedAt
	document.entries[id] = derived
	if err := writeDerivedMetadataDocument(store.RootDir, document); err != nil {
		store.reportStorageIssue(ctx, core.JobMetadataIntegrity,
			fmt.Errorf("failed to save TVMaze metadata for %s: %w", id, err))
		return err
	}
	metadata := document.entries
	// This sidecar entry was just rewritten from the item itself, so it carries
	// the host's current values: no ownership exception applies here.
	if current, ok := store.CachedState.Items[id]; ok {
		applyDerivedShowMetadata(&current, metadata[id], false)
		store.CachedState.Items[id] = current
	}
	if current, ok := store.CachedState.Trash[id]; ok {
		applyDerivedShowMetadata(&current, metadata[id], false)
		store.CachedState.Trash[id] = current
	}
	store.cachedRevision = core.RevisionForState(*store.CachedState)
	core.GlobalHub.Broadcast()
	return nil
}

// DeleteDerivedMetadata forgets the provider entry for an id. Purging a title or
// changing its medium must not leave an entry the next load would lay back over
// the item it no longer describes.
func (store *JSONLStore) DeleteDerivedMetadata(ctx context.Context, id string) error {
	document, cid, release, err := store.beginDerivedEdit(ctx, id)
	if err != nil {
		return err
	}
	defer release()
	_, entryFound := document.entries[cid]
	_, rawFound := document.raw[cid]
	if !entryFound && !rawFound {
		return nil
	}
	delete(document.entries, cid)
	delete(document.raw, cid)
	if err := writeDerivedMetadataDocument(store.RootDir, document); err != nil {
		store.reportStorageIssue(ctx, core.JobMetadataIntegrity,
			fmt.Errorf("failed to delete stale TVMaze metadata for %s: %w", cid, err))
		return err
	}
	// Cached items still carry the overlay the deleted entry produced.
	store.invalidateLocked()
	return nil
}

// RecordTagOverrides updates suppression state only for items with existing
// derived metadata.
func (store *JSONLStore) RecordTagOverrides(ctx context.Context, id string, previous, updated *[]string) error {
	suppressed, err := store.TagOverridesAfter(ctx, id, previous, updated)
	if err != nil {
		return err
	}
	return store.SetTagOverrides(ctx, id, suppressed)
}

// TagOverridesAfter previews the replicated suppression effect without
// changing the shared sidecar. The resulting list is journaled with the item
// update so another master can rebuild the sidecar after failover.
func (store *JSONLStore) TagOverridesAfter(ctx context.Context, id string, previous, updated *[]string) ([]string, error) {
	document, cid, release, err := store.beginDerivedEdit(ctx, id)
	if err != nil {
		return nil, err
	}
	defer release()
	entry, ok := document.entries[cid]
	if !ok {
		return nil, nil
	}
	genreTags := lo.FromPtr(entry.GenreTags)
	if len(genreTags) == 0 {
		genreTags = lo.FromPtr(genreTagsFromGenres(entry.Genres))
	}
	suppressed := tagOverridesAfter(lo.FromPtr(previous), lo.FromPtr(updated), genreTags,
		entry.SuppressedTags)
	return slices.Clone(suppressed), nil
}

// SetTagOverrides applies a suppression delta carried by a replicated event.
// A missing derived entry is retained in WatchlistState and applied when that
// entry is next created by a provider refresh.
func (store *JSONLStore) SetTagOverrides(ctx context.Context, id string, suppressed []string) error {
	document, cid, release, err := store.beginDerivedEdit(ctx, id)
	if err != nil {
		return err
	}
	defer release()
	entry, ok := document.entries[cid]
	if !ok || slices.Equal(suppressed, entry.SuppressedTags) {
		return nil
	}
	entry.SuppressedTags = slices.Clone(suppressed)
	document.entries[cid] = entry
	if err := writeDerivedMetadataDocument(store.RootDir, document); err != nil {
		store.reportStorageIssue(ctx, core.JobMetadataIntegrity,
			fmt.Errorf("failed to save TVMaze tag overrides for %s: %w", cid, err))
		return err
	}
	return nil
}

// HasDerivedMetadata reports whether the sidecar holds an entry for the item.
// Only such an item is overlaid from it on load, so only such an item has to
// mirror its provider-owned journal fields back into the sidecar.
func (store *JSONLStore) HasDerivedMetadata(ctx context.Context, id string) (bool, error) {
	document, cid, release, err := store.beginDerivedEdit(ctx, id)
	if err != nil {
		return false, err
	}
	defer release()
	_, found := document.entries[cid]
	return found, nil
}

// beginDerivedEdit validates the id and takes the store lock, returning the
// sidecar it guards. Callers must defer release.
func (store *JSONLStore) beginDerivedEdit(ctx context.Context, id string) (derivedMetadataDocument, string, func(), error) {
	if err := ctx.Err(); err != nil {
		return derivedMetadataDocument{}, "", func() {}, err
	}
	cid := core.CleanID(id)
	if cid == "" {
		return derivedMetadataDocument{}, "", func() {}, errors.New("derived metadata id is required")
	}
	store.mu.Lock()
	document, err := store.readDerivedMetadataDocument(ctx)
	if err != nil {
		store.mu.Unlock()
		return derivedMetadataDocument{}, "", func() {}, err
	}
	return document, cid, store.mu.Unlock, nil
}

// TagOverrides returns the genre tags the user removed for an item. A provider
// refresh reads them so it does not report a tag it may not re-add as a change.
func (store *JSONLStore) TagOverrides(ctx context.Context, id string) ([]string, error) {
	if err := ctx.Err(); err != nil {
		return nil, err
	}
	store.mu.Lock()
	defer store.mu.Unlock()
	if store.CachedState != nil {
		if tags, found := store.CachedState.TagSuppressions[core.CleanID(id)]; found {
			return slices.Clone(tags), nil
		}
	}
	document, err := store.readDerivedMetadataDocument(ctx)
	if err != nil {
		return nil, err
	}
	return append([]string{}, document.entries[core.CleanID(id)].SuppressedTags...), nil
}

func mergeReplicatedTagSuppressions(document *derivedMetadataDocument, suppressions map[string][]string) bool {
	changed := false
	for id, tags := range suppressions {
		entry, found := document.entries[core.CleanID(id)]
		if !found || slices.Equal(entry.SuppressedTags, tags) {
			continue
		}
		entry.SuppressedTags = slices.Clone(tags)
		document.entries[core.CleanID(id)] = entry
		changed = true
	}
	return changed
}

// derivedMetadataDocument is the decoded sidecar plus its raw entries, so a
// rewrite can keep members this build does not model.
type derivedMetadataDocument struct {
	entries map[string]derivedShowMetadata
	raw     map[string]map[string]jsontext.Value
	issue   error
}

const (
	DerivedMetadataFilename        = "tvmaze_metadata.json"
	DerivedMetadataRecoveryDirName = "tvmaze-metadata-recovery"
)

func ReadDerivedMetadata(rootDir string) (map[string]derivedShowMetadata, error) {
	document, err := readDerivedMetadataDocument(rootDir)
	if err != nil {
		return nil, err
	}
	return document.entries, nil
}

func readDerivedMetadataDocument(rootDir string) (derivedMetadataDocument, error) {
	document := derivedMetadataDocument{
		entries: make(map[string]derivedShowMetadata),
		raw:     make(map[string]map[string]jsontext.Value),
	}
	path := filepath.Join(rootDir, DerivedMetadataFilename)
	data, err := os.ReadFile(path)
	if errors.Is(err, os.ErrNotExist) {
		return document, nil
	}
	if err != nil {
		readErr := fmt.Errorf("read TVMaze metadata: %w", err)
		document.issue = readErr
		return document, readErr
	}

	var typed map[string]derivedShowMetadata
	var raw map[string]map[string]jsontext.Value
	typedErr := json.Unmarshal(data, &typed)
	rawErr := json.Unmarshal(data, &raw)
	if typedErr == nil {
		if typed != nil {
			document.entries = typed
		}
		if rawErr == nil && raw != nil {
			document.raw = raw
		}
		return document, nil
	}

	// A newer writer can make an entry undecodable for this build. Quarantine
	// the bytes, but keep every entry that still decodes so manual suppressions
	// (which live only here) are not forgotten by the rebuilt sidecar.
	if rawErr == nil {
		for id, object := range raw {
			encoded, err := json.Marshal(object)
			if err != nil {
				continue
			}
			var entry derivedShowMetadata
			if err := json.Unmarshal(encoded, &entry); err != nil {
				continue
			}
			document.entries[id] = entry
			document.raw[id] = object
		}
	}
	recoveryPath, quarantineErr := quarantineCorruptFile(rootDir, DerivedMetadataRecoveryDirName, "tvmaze_metadata", path, true)
	if quarantineErr != nil {
		document.issue = fmt.Errorf("decode TVMaze metadata: %w; preserving corrupt sidecar failed: %w", typedErr, quarantineErr)
		return document, document.issue
	}
	document.issue = fmt.Errorf("corrupt TVMaze metadata quarantined at %s; rebuilt from %d readable entry records: %w",
		recoveryPath, len(document.entries), typedErr)
	slog.Error("Quarantined corrupt TVMaze metadata sidecar; rebuilding from readable entries",
		"path", path, "recovery", recoveryPath, "kept", len(document.entries), "error", typedErr)
	if len(document.entries) > 0 {
		if err := writeDerivedMetadataDocument(rootDir, document); err != nil {
			slog.Warn("Failed to rewrite salvaged TVMaze metadata", "error", err)
			document.issue = fmt.Errorf("%w; rewriting salvaged TVMaze metadata failed: %w", document.issue, err)
		}
	}
	return document, nil
}

func (store *JSONLStore) readDerivedMetadataDocument(ctx context.Context) (derivedMetadataDocument, error) {
	document, err := readDerivedMetadataDocument(store.RootDir)
	if document.issue != nil {
		store.reportStorageIssue(ctx, core.JobMetadataIntegrity, document.issue)
	}
	if err != nil && document.issue == nil {
		store.reportStorageIssue(ctx, core.JobMetadataIntegrity, err)
	}
	return document, err
}

func writeDerivedMetadataDocument(rootDir string, document derivedMetadataDocument) error {
	encoded, err := encodeDerivedMetadataDocument(document)
	if err != nil {
		return fmt.Errorf("encode TVMaze metadata: %w", err)
	}
	metadataPath := filepath.Join(rootDir, DerivedMetadataFilename)
	if err := core.WriteFileAtomicInDir(metadataPath, append(encoded, '\n'), 0o755, 0o644); err != nil {
		return fmt.Errorf("write TVMaze metadata: %w", err)
	}
	return nil
}

// encodeDerivedMetadataDocument lays each typed entry over the raw entry with the
// same id, so provider refreshes keep unsupported members and other records.
func encodeDerivedMetadataDocument(document derivedMetadataDocument) ([]byte, error) {
	entries := make(map[string]jsontext.Value, len(document.entries)+len(document.raw))
	for id, raw := range document.raw {
		encoded, err := json.Marshal(raw, json.Deterministic(true))
		if err != nil {
			return nil, err
		}
		entries[id] = jsontext.Value(encoded)
	}
	for id, entry := range document.entries {
		encoded, err := encodeDerivedShowMetadata(entry, document.raw[id])
		if err != nil {
			return nil, err
		}
		entries[id] = encoded
	}
	return core.MarshalIndent(entries, json.Deterministic(true))
}

func encodeDerivedShowMetadata(entry derivedShowMetadata, previous map[string]jsontext.Value) (jsontext.Value, error) {
	return core.OverlayTypedRecord(entry, previous, derivedShowMetadataKeys)
}

func derivedShowMetadataFromItem(item core.MediaItem) derivedShowMetadata {
	cloned := core.CloneMediaItem(item)
	return derivedShowMetadata{
		TvmazeID:              cloned.TvmazeID,
		LatestSeason:          cloned.TotalUnits,
		NextAirDate:           cloned.NextReleaseDate,
		NextAirSeason:         cloned.NextReleaseUnit,
		PremiereStartedSeason: cloned.PremiereStartedSeason,
		PremiereStartedDate:   cloned.PremiereStartedDate,
		LastAirDate:           cloned.LastAirDate,
		Status:                cloned.Status,
		LastCheckedAt:         cloned.LastCheckedAt,
		Genres:                cloned.Genres,
		GenreTags:             genreTagsFromGenres(cloned.Genres),
		Synopsis:              cloned.Synopsis,
	}
}

func genreTagsFromGenres(genres *[]string) *[]string {
	if genres == nil {
		return nil
	}
	tags := lo.FilterMap(*genres, func(genre string, _ int) (string, bool) {
		normalized := strings.ToUpper(strings.TrimSpace(genre))
		return normalized, normalized != ""
	})
	if len(tags) == 0 {
		return nil
	}
	return &tags
}

func containsTagFold(tags []string, tag string) bool {
	return lo.ContainsBy(tags, func(existing string) bool {
		return strings.EqualFold(existing, tag)
	})
}

// mergeGenreTags adds the uppercase genre tags a title's provider reports,
// skipping any the user deleted. The item's own tags always win.
func MergeGenreTags(userTags *[]string, genres *[]string, suppressed []string) *[]string {
	merged := []string{}
	if userTags != nil {
		merged = append(merged, *userTags...)
	}
	if genreTags := genreTagsFromGenres(genres); genreTags != nil {
		for _, tag := range *genreTags {
			if containsTagFold(merged, tag) || containsTagFold(suppressed, tag) {
				continue
			}
			merged = append(merged, tag)
		}
	}
	if len(merged) == 0 {
		return nil
	}
	return &merged
}

func tagOverridesAfter(previous, updated, genreTags, suppressed []string) []string {
	// An empty tag set has always meant "no user tags", which is what lets the
	// provider's genres stand in for them. Clearing every tag is therefore a
	// reset to the fallback, not a removal of each derived tag.
	if len(updated) == 0 {
		return nil
	}
	result := append([]string{}, suppressed...)
	removed := lo.Filter(previous, func(tag string, _ int) bool {
		return !containsTagFold(updated, tag)
	})
	added := lo.Filter(updated, func(tag string, _ int) bool {
		return !containsTagFold(previous, tag)
	})
	for _, tag := range removed {
		if containsTagFold(genreTags, tag) && !containsTagFold(result, tag) {
			result = append(result, strings.ToUpper(strings.TrimSpace(tag)))
		}
	}
	if len(added) == 0 {
		return result
	}
	return lo.Filter(result, func(tag string, _ int) bool {
		return !containsTagFold(added, tag)
	})
}

// Journal timestamps and the sidecar can each carry a change the other has not seen.
func newerTime(current, candidate *time.Time) *time.Time {
	if candidate == nil {
		return current
	}
	if current == nil || candidate.After(*current) {
		return core.ClonePointer(candidate)
	}
	return current
}

// applyDerivedShowMetadata overlays TVMaze data, except season/release fields
// owned by a usable AniList record; a lagging synced sidecar must not replace them.
func applyDerivedShowMetadata(item *core.MediaItem, metadata derivedShowMetadata, keepSeasons bool) {
	item.TvmazeID = core.ClonePointer(metadata.TvmazeID)
	if !keepSeasons {
		item.TotalUnits = core.ClonePointer(metadata.LatestSeason)
		item.NextReleaseDate = core.ClonePointer(metadata.NextAirDate)
		item.NextReleaseUnit = core.ClonePointer(metadata.NextAirSeason)
		item.PremiereStartedSeason = core.ClonePointer(metadata.PremiereStartedSeason)
		item.PremiereStartedDate = core.ClonePointer(metadata.PremiereStartedDate)
		item.LastAirDate = core.ClonePointer(metadata.LastAirDate)
		item.Status = core.ClonePointer(metadata.Status)
	} else if staleSeasonFields(item, metadata) {
		slog.Debug("Watchlist: ignoring stale TVMaze metadata for a watch-order owned title",
			"id", item.ID, "title", item.Title,
			"item_total_units", lo.FromPtr(item.TotalUnits),
			"sidecar_total_units", lo.FromPtr(metadata.LatestSeason),
			"item_next_release", lo.FromPtr(item.NextReleaseDate),
			"sidecar_next_release", lo.FromPtr(metadata.NextAirDate))
	}
	item.LastCheckedAt = core.ClonePointer(metadata.LastCheckedAt)
	item.UpdatedAt = newerTime(item.UpdatedAt, metadata.UpdatedAt)
	item.Genres = core.ClonePointer(metadata.Genres)
	item.Synopsis = core.ClonePointer(metadata.Synopsis)
	item.Tags = MergeGenreTags(item.Tags, metadata.Genres, metadata.SuppressedTags)
}

// staleSeasonFields reports whether the sidecar would change a season field the
// item already holds a different value for, which is what betting on the sidecar
// would lose.
func staleSeasonFields(item *core.MediaItem, metadata derivedShowMetadata) bool {
	if metadata.LatestSeason != nil && lo.FromPtr(item.TotalUnits) != *metadata.LatestSeason {
		return true
	}
	if metadata.NextAirDate != nil && lo.FromPtr(item.NextReleaseDate) != *metadata.NextAirDate {
		return true
	}
	return metadata.PremiereStartedSeason != nil &&
		lo.FromPtr(item.PremiereStartedSeason) != *metadata.PremiereStartedSeason
}

// applyDerivedMetadataToState overlays the sidecar. seasonOwner reports whether a
// title's seasons belong to a usable AniList watch order; nil means nothing does.
// Season and air-date fields describe a series, so they are kept off any other
// medium an entry may still name after a type correction or a merged peer edit.
func applyDerivedMetadataToState(state *core.WatchlistState, metadata map[string]derivedShowMetadata,
	seasonOwner func(core.MediaItem) bool,
) {
	for id, derived := range metadata {
		id = core.CleanID(id)
		if item, ok := state.Items[id]; ok {
			keepSeasons := !item.IsTV() || (seasonOwner != nil && seasonOwner(item))
			applyDerivedShowMetadata(&item, derived, keepSeasons)
			if err := state.ManualMetadata[id].Apply(&item); err != nil {
				slog.Error("Invalid manual metadata", "id", id, "error", err)
			}
			state.Items[id] = item
		}
		if item, ok := state.Trash[id]; ok {
			keepSeasons := !item.IsTV() || (seasonOwner != nil && seasonOwner(item))
			applyDerivedShowMetadata(&item, derived, keepSeasons)
			if err := state.ManualMetadata[id].Apply(&item); err != nil {
				slog.Error("Invalid manual metadata", "id", id, "error", err)
			}
			state.Trash[id] = item
		}
	}
}
