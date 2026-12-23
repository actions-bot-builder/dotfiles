// Machine-local item state that must not reach the shared journal.

package watchlist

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
	"github.com/samber/lo"
)

// library_state.json holds this host's view of shared titles: the collection a
// title was filed under, the KOReader reading date, the poster review state, and
// the ignored Kindle imports. None of it is journaled or synchronized — it
// describes one machine, not the library.
const localStateRevision = 1

const (
	localStateFilename        = "library_state.json"
	patchWALFilename          = "patch_wal.json"
	localStateRecoveryDirName = "local-state-recovery"
)

type localItemState struct {
	Collection string                    `json:"collection,omitzero"`
	LastRead   string                    `json:"last_read,omitzero"`
	Poster     string                    `json:"poster,omitzero"` // auto, review or manual
	Unknown    map[string]jsontext.Value `json:"-"`
}

type localState struct {
	Revision             int                       `json:"revision"`
	Items                map[string]localItemState `json:"items"`
	IgnoredKindleBooks   []string                  `json:"ignored_kindle_books"`
	SeriesGraphOverrides map[string]int64          `json:"series_graph_overrides,omitzero"`
	AppliedOperations    map[string]string         `json:"applied_operations,omitzero"`
	Unknown              map[string]jsontext.Value `json:"-"`
}

var (
	localStateJSONStructFields     = jsonStructFieldsFor(localState{})
	localStateJSONFields           = localStateJSONStructFields.names()
	localItemStateJSONStructFields = jsonStructFieldsFor(localItemState{})
	localItemStateJSONFields       = localItemStateJSONStructFields.names()
	localStateItemsFieldName       = localStateJSONStructFields.key("Items")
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

func localStateDir() string {
	return localStateDirForBase(getBaseDir())
}

func localStateDirForBase(baseDir string) string {
	storageMu.RLock()
	if customStorage != nil && customStorage.StateDir != "" {
		stateDir := customStorage.StateDir
		storageMu.RUnlock()
		return stateDir
	}
	storageMu.RUnlock()
	configDir, err := os.UserConfigDir()
	if err != nil {
		configDir = filepath.Join(os.Getenv("HOME"), ".config")
	}
	defaultBaseDir := filepath.Join(configDir, mymediaDirName)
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

func localStatePath(baseDir string) string {
	return filepath.Join(localStateDirForBase(baseDir), localStateFilename)
}

func patchWALPath() string {
	return filepath.Join(localStateDir(), patchWALFilename)
}

// A missing or malformed file leaves the state empty; a broken sidecar must
// never keep the library from loading.
func loadLocalState(baseDir string) localState {
	state := localState{Revision: localStateRevision, Items: map[string]localItemState{}}
	data, err := os.ReadFile(localStatePath(baseDir))
	if err != nil {
		if !os.IsNotExist(err) {
			slog.Warn("Watchlist: failed to read machine-local library state", "error", err)
			reportCurrentStorageIssue(context.Background(), jobLocalStateIntegrity,
				fmt.Errorf("machine-local library state could not be read; local collection, reading, or poster details may be unavailable: %w", err))
		}
		return state
	}
	if err := json.Unmarshal(data, &state); err != nil {
		slog.Warn("Watchlist: ignoring malformed machine-local library state", "error", err)
		reportCurrentStorageIssue(context.Background(), jobLocalStateIntegrity,
			fmt.Errorf("malformed machine-local library state was ignored; local collection, reading, and poster details may be lost: %w", err))
		return localState{Revision: localStateRevision, Items: map[string]localItemState{}}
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
		state.Items = map[string]localItemState{}
	}
	if state.AppliedOperations == nil {
		state.AppliedOperations = map[string]string{}
	}
	return state
}

func saveLocalState(baseDir string, state localState) (resultErr error) {
	defer func() {
		if resultErr != nil {
			reportCurrentStorageIssue(context.Background(), jobLocalStateIntegrity,
				fmt.Errorf("failed to save machine-local library state; local collection, reading, or poster details may not persist: %w", resultErr))
		}
	}()
	path := localStatePath(baseDir)
	if current, err := os.ReadFile(path); err == nil {
		var existing localState
		if err := json.Unmarshal(current, &existing); err != nil {
			// Refusing to write would wedge every later edit with no way back:
			// nothing repairs the file automatically, and each retried PATCH
			// would keep answering 500. Quarantine the bytes for a human and
			// rebuild the machine-local state instead; the shared journal is
			// untouched, so only this host's collection/poster/reading fields
			// start empty.
			recoveryPath, quarantineErr := quarantineLocalStateFile(path)
			if quarantineErr != nil {
				reportCurrentStorageIssue(context.Background(), jobLocalStateIntegrity,
					fmt.Errorf("preserving unreadable machine-local library state failed: %w; original decode error: %w", quarantineErr, err))
				return fmt.Errorf("preserve unreadable machine-local library state: %w; %w", quarantineErr, err)
			}
			reportCurrentStorageIssue(context.Background(), jobLocalStateIntegrity,
				fmt.Errorf("unreadable machine-local library state was quarantined at %s; local collection, reading, and poster details were rebuilt empty: %w", recoveryPath, err))
			slog.Error("Watchlist: quarantined unreadable machine-local library state",
				"path", path, "recovery", recoveryPath, "error", err)
		} else if existing.Revision > localStateRevision {
			return fmt.Errorf("refusing to replace machine-local library state revision %d with revision %d", existing.Revision, localStateRevision)
		}
	} else if !os.IsNotExist(err) {
		return err
	}
	state.Revision = localStateRevision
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
	return writeFileAtomicInDir(path, append(data, '\n'), 0o700, 0o644)
}

// overlayLocalItems re-encodes the items object of a marshaled localState with
// each item's unmodelled members merged back. The object is decoded once;
// re-parsing it per item made saving a large library quadratic.
func overlayLocalItems(stored jsontext.Value, items map[string]localItemState) (jsontext.Value, error) {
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
	return omnitray.QuarantineFile(path, filepath.Join(filepath.Dir(path), localStateRecoveryDirName),
		"library_state", ".json")
}

func (state localState) ignored(id string) bool {
	return slices.Contains(state.IgnoredKindleBooks, cleanID(id))
}

// overlaid copies in this host's metadata, so callers never see a shared item
// with another machine's collection or poster choice.
func (state localState) overlaid(item MediaItem) MediaItem {
	if local, ok := state.Items[cleanID(item.ID)]; ok {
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
	key := cleanID(id)
	if key == "" {
		return nil
	}
	state := loadLocalState(baseDir)
	if _, found := state.Items[key]; !found {
		return nil
	}
	delete(state.Items, key)
	return saveLocalState(baseDir, state)
}

// patchLocalState stores the machine-local fields a patch carried. An empty
// value clears a field, an absent one leaves it alone. Callers hold the storage
// lock.
func patchLocalState(id string, patch PatchItemPayload) error {
	if patch.Collection == nil && patch.LastRead == nil && patch.PosterStatus == nil &&
		patch.KindleIgnored == nil {
		return nil
	}
	baseDir := getBaseDir()
	state := loadLocalState(baseDir)
	applyLocalPatch(&state, id, patch)
	return saveLocalState(baseDir, state)
}

func applyLocalPatch(state *localState, id string, patch PatchItemPayload) {
	key := cleanID(id)
	local := state.Items[key]
	if patch.Collection != nil {
		local.Collection = strings.TrimSpace(*patch.Collection)
	}
	if patch.LastRead != nil {
		local.LastRead = strings.TrimSpace(*patch.LastRead)
	}
	if patch.PosterStatus != nil {
		local.Poster = cleanID(*patch.PosterStatus)
		if local.Poster == posterStatusClearValue {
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
