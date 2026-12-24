// Machine-local item state that must not reach the shared journal.

package storage

import (
	"context"
	"encoding/json/jsontext"
	"encoding/json/v2"
	"fmt"
	"log/slog"
	"os"
	"path/filepath"
	"slices"
	"strings"

	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray"
	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	"github.com/samber/lo"
)

// library_state.json holds this host's view of shared titles: the collection a
// title was filed under, the KOReader reading date, the poster review state, and
// the ignored Kindle imports. None of it is journaled or synchronized — it
// describes one machine, not the library.
const LocalStateRevision = 1

const (
	LocalStateFilename        = "library_state.json"
	PatchWALFilename          = "patch_wal.json"
	LocalStateRecoveryDirName = "local-state-recovery"
)

type LocalItemState struct {
	Collection string                    `json:"collection,omitzero"`
	LastRead   string                    `json:"last_read,omitzero"`
	Poster     string                    `json:"poster,omitzero"` // auto, review or manual
	Unknown    map[string]jsontext.Value `json:"-"`
}

type LocalState struct {
	Revision             int                       `json:"revision"`
	Items                map[string]LocalItemState `json:"items"`
	IgnoredKindleBooks   []string                  `json:"ignored_kindle_books"`
	SeriesGraphOverrides map[string]int64          `json:"series_graph_overrides,omitzero"`
	AppliedOperations    map[string]string         `json:"applied_operations,omitzero"`
	Unknown              map[string]jsontext.Value `json:"-"`
}

var (
	localStateJSONStructFields     = core.JsonStructFieldsFor(LocalState{})
	localStateJSONFields           = localStateJSONStructFields.Names()
	localItemStateJSONStructFields = core.JsonStructFieldsFor(LocalItemState{})
	localItemStateJSONFields       = localItemStateJSONStructFields.Names()
	localStateItemsFieldName       = localStateJSONStructFields.Key("Items")
)

func unknownJSONFields(fields map[string]jsontext.Value, known map[string]struct{}) map[string]jsontext.Value {
	unknown := make(map[string]jsontext.Value)
	for key, value := range fields {
		if _, owned := known[key]; !owned {
			unknown[key] = value
		}
	}
	return unknown
}

func LocalStateDir() string {
	return localStateDirForBase(core.GetBaseDir())
}

func localStateDirForBase(baseDir string) string {
	core.StorageMu.RLock()
	if core.CustomStorage != nil && core.CustomStorage.StateDir != "" {
		stateDir := core.CustomStorage.StateDir
		core.StorageMu.RUnlock()
		return stateDir
	}
	core.StorageMu.RUnlock()
	configDir, err := os.UserConfigDir()
	if err != nil {
		configDir = filepath.Join(os.Getenv("HOME"), ".config")
	}
	defaultBaseDir := filepath.Join(configDir, core.MymediaDirName)
	if filepath.Clean(baseDir) != filepath.Clean(defaultBaseDir) {
		// Explicit temporary roots used by embedded/test configurations stay
		// self-contained unless they provide a separate StateDir.
		return baseDir
	}

	stateHome := strings.TrimSpace(os.Getenv("XDG_STATE_HOME"))
	if stateHome == "" || !filepath.IsAbs(stateHome) {
		home, err := os.UserHomeDir()
		if err != nil {
			home = filepath.Join(os.Getenv("HOME"), ".local")
		}
		stateHome = filepath.Join(home, ".local", "state")
	}
	return filepath.Join(stateHome, "watchlistd")
}

func LocalStatePath(baseDir string) string {
	return filepath.Join(localStateDirForBase(baseDir), LocalStateFilename)
}

func PatchWALPath() string {
	return filepath.Join(LocalStateDir(), PatchWALFilename)
}

// A missing or malformed file leaves the state empty; a broken sidecar must
// never keep the library from loading.
func LoadLocalState(baseDir string) LocalState {
	state := LocalState{Revision: LocalStateRevision, Items: map[string]LocalItemState{}}
	data, err := os.ReadFile(LocalStatePath(baseDir))
	if err != nil {
		if !os.IsNotExist(err) {
			slog.Warn("Watchlist: failed to read machine-local library state", "error", err)
			reportCurrentStorageIssue(context.Background(), core.JobLocalStateIntegrity,
				fmt.Errorf("machine-local library state could not be read; local collection, reading, or poster details may be unavailable: %w", err))
		}
		return state
	}
	if err := json.Unmarshal(data, &state); err != nil {
		slog.Warn("Watchlist: ignoring malformed machine-local library state", "error", err)
		reportCurrentStorageIssue(context.Background(), core.JobLocalStateIntegrity,
			fmt.Errorf("malformed machine-local library state was ignored; local collection, reading, and poster details may be lost: %w", err))
		return LocalState{Revision: LocalStateRevision, Items: map[string]LocalItemState{}}
	}
	var root map[string]jsontext.Value
	_ = json.Unmarshal(data, &root)
	state.Unknown = unknownJSONFields(root, localStateJSONFields)
	// Decode the members once: every /api/items response overlays this file, so
	// re-parsing it per item turned a large library into quadratic work.
	var storedItems map[string]jsontext.Value
	_ = json.Unmarshal(root[localStateItemsFieldName], &storedItems)
	for id, item := range state.Items {
		var rawItem map[string]jsontext.Value
		_ = json.Unmarshal(storedItems[id], &rawItem)
		item.Unknown = unknownJSONFields(rawItem, localItemStateJSONFields)
		state.Items[id] = item
	}
	if state.Items == nil {
		state.Items = map[string]LocalItemState{}
	}
	if state.AppliedOperations == nil {
		state.AppliedOperations = map[string]string{}
	}
	return state
}

func SaveLocalState(baseDir string, state LocalState) (resultErr error) {
	defer func() {
		if resultErr != nil {
			reportCurrentStorageIssue(context.Background(), core.JobLocalStateIntegrity,
				fmt.Errorf("failed to save machine-local library state; local collection, reading, or poster details may not persist: %w", resultErr))
		}
	}()
	path := LocalStatePath(baseDir)
	if current, err := os.ReadFile(path); err == nil {
		var existing LocalState
		if err := json.Unmarshal(current, &existing); err != nil {
			// Refusing to write would wedge every later edit with no way back:
			// nothing repairs the file automatically, and each retried PATCH
			// would keep answering 500. Quarantine the bytes for a human and
			// rebuild the machine-local state instead; the shared journal is
			// untouched, so only this host's collection/poster/reading fields
			// start empty.
			recoveryPath, quarantineErr := quarantineLocalStateFile(path)
			if quarantineErr != nil {
				reportCurrentStorageIssue(context.Background(), core.JobLocalStateIntegrity,
					fmt.Errorf("preserving unreadable machine-local library state failed: %w; original decode error: %w", quarantineErr, err))
				return fmt.Errorf("preserve unreadable machine-local library state: %w; %w", quarantineErr, err)
			}
			reportCurrentStorageIssue(context.Background(), core.JobLocalStateIntegrity,
				fmt.Errorf("unreadable machine-local library state was quarantined at %s; local collection, reading, and poster details were rebuilt empty: %w", recoveryPath, err))
			slog.Error("Watchlist: quarantined unreadable machine-local library state",
				"path", path, "recovery", recoveryPath, "error", err)
		} else if existing.Revision > LocalStateRevision {
			return fmt.Errorf("refusing to replace machine-local library state revision %d with revision %d", existing.Revision, LocalStateRevision)
		}
	} else if !os.IsNotExist(err) {
		return err
	}
	state.Revision = LocalStateRevision
	// json/v2 marshals a map in iteration order, so a save would otherwise write
	// a different byte order every time. Callers hash this file into the revision
	// clients poll, so an unchanged save must produce unchanged bytes.
	data, err := json.Marshal(state, json.FormatNilSliceAsNull(true), json.Deterministic(true))
	if err != nil {
		return err
	}
	var root map[string]jsontext.Value
	if err := json.Unmarshal(data, &root); err != nil {
		return err
	}
	if root == nil {
		root = make(map[string]jsontext.Value)
	}
	for key, value := range state.Unknown {
		root[key] = value
	}
	if len(state.Items) > 0 {
		encoded, err := overlayLocalItems(root[localStateItemsFieldName], state.Items)
		if err != nil {
			return err
		}
		root[localStateItemsFieldName] = encoded
	}
	data, err = json.Marshal(root, json.Deterministic(true))
	if err != nil {
		return err
	}
	return core.WriteFileAtomicInDir(path, append(data, '\n'), 0o700, 0o644)
}

// overlayLocalItems re-encodes the items object of a marshaled localState with
// each item's unmodelled members merged back. The object is decoded once;
// re-parsing it per item made saving a large library quadratic.
func overlayLocalItems(stored jsontext.Value, items map[string]LocalItemState) (jsontext.Value, error) {
	var raw map[string]jsontext.Value
	if len(stored) > 0 {
		if err := json.Unmarshal(stored, &raw); err != nil {
			return nil, err
		}
	}
	if raw == nil {
		raw = make(map[string]jsontext.Value, len(items))
	}
	for id, item := range items {
		encoded, err := json.Marshal(item)
		if err != nil {
			return nil, err
		}
		var itemFields map[string]jsontext.Value
		if err := json.Unmarshal(encoded, &itemFields); err != nil {
			return nil, err
		}
		if itemFields == nil {
			itemFields = make(map[string]jsontext.Value)
		}
		for key, value := range item.Unknown {
			itemFields[key] = value
		}
		encoded, err = json.Marshal(itemFields, json.Deterministic(true))
		if err != nil {
			return nil, err
		}
		raw[id] = encoded
	}
	return json.Marshal(raw, json.Deterministic(true))
}

// quarantineLocalStateFile moves an unreadable sidecar into a sibling recovery
// directory, leaving the original path free for the rebuilt state.
func quarantineLocalStateFile(path string) (string, error) {
	return omnitray.QuarantineFile(path, filepath.Join(filepath.Dir(path), LocalStateRecoveryDirName),
		"library_state", ".json")
}

func (state LocalState) ignored(id string) bool {
	return slices.Contains(state.IgnoredKindleBooks, core.CleanID(id))
}

// overlaid copies in this host's metadata, so callers never see a shared item
// with another machine's collection or poster choice.
func (state LocalState) Overlaid(item core.MediaItem) core.MediaItem {
	if local, ok := state.Items[core.CleanID(item.ID)]; ok {
		if local.Collection != "" {
			item.Collection = &local.Collection
		}
		if local.LastRead != "" {
			item.LastRead = &local.LastRead
		}
		if local.Poster != "" {
			item.PosterStatus = &local.Poster
		}
	}
	if state.ignored(item.ID) {
		item.KindleIgnored = lo.ToPtr(true)
	}
	return item
}

// forgetLocalStateItem drops a purged id's machine-local fields. They are not
// event-sourced, so nothing else removes the entry a re-add would inherit.
func forgetLocalStateItem(baseDir, id string) error {
	key := core.CleanID(id)
	if key == "" {
		return nil
	}
	state := LoadLocalState(baseDir)
	if _, found := state.Items[key]; !found {
		return nil
	}
	delete(state.Items, key)
	return SaveLocalState(baseDir, state)
}

// patchLocalState stores the machine-local fields a patch carried. An empty
// value clears a field, an absent one leaves it alone. Callers hold the storage
// lock.
func PatchLocalState(id string, patch core.PatchItemPayload) error {
	if patch.Collection == nil && patch.LastRead == nil && patch.PosterStatus == nil &&
		patch.KindleIgnored == nil {
		return nil
	}
	baseDir := core.GetBaseDir()
	state := LoadLocalState(baseDir)
	applyLocalPatch(&state, id, patch)
	return SaveLocalState(baseDir, state)
}

func applyLocalPatch(state *LocalState, id string, patch core.PatchItemPayload) {
	key := core.CleanID(id)
	local := state.Items[key]
	if patch.Collection != nil {
		local.Collection = strings.TrimSpace(*patch.Collection)
	}
	if patch.LastRead != nil {
		local.LastRead = strings.TrimSpace(*patch.LastRead)
	}
	if patch.PosterStatus != nil {
		local.Poster = core.CleanID(*patch.PosterStatus)
		if local.Poster == core.PosterStatusClearValue {
			local.Poster = ""
		}
	}
	if local.Collection == "" && local.LastRead == "" && local.Poster == "" && len(local.Unknown) == 0 {
		delete(state.Items, key)
	} else {
		state.Items[key] = local
	}
	if patch.KindleIgnored != nil {
		state.IgnoredKindleBooks = slices.DeleteFunc(state.IgnoredKindleBooks,
			func(ignored string) bool { return ignored == key })
		if *patch.KindleIgnored {
			state.IgnoredKindleBooks = append(state.IgnoredKindleBooks, key)
			slices.Sort(state.IgnoredKindleBooks)
		}
	}
}
