// Versioned host-local registry of protected folders and their mount state.
package protection

import (
	"bytes"
	"encoding/json"
	"errors"
	"fmt"
	"maps"
	"os"
	"path/filepath"
	"strconv"
	"strings"
	"time"

	"github.com/actions-bot-builder/dotfiles/libs/go-common/filelock"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray"
)

const (
	RegistryRevision = 1
	RegistryFilename = "protected-folders.json"
)

const (
	StateDiscovered      = "DISCOVERED"
	StatePreparing       = "PREPARING"
	StateBackingReady    = "BACKING_READY"
	StateMounting        = "MOUNTING"
	StateProtected       = "PROTECTED"
	StateInherited       = "INHERITED"
	StateFailed          = "FAILED"
	StateDegraded        = "DEGRADED"
	StateRecoveryPending = "RECOVERY_PENDING"
	StateUnprotecting    = "UNPROTECTING"
	StateUnprotected     = "UNPROTECTED"
)

const (
	SourceMPV    = "mpv"
	SourceManual = "manual"
)

var (
	ErrRegistryReadOnly = errors.New("protected-folder registry is read-only")
	ErrRegistryCorrupt  = errors.New("protected-folder registry is unreadable")
)

// Folder is one persistent protected-folder record.
type Folder struct {
	ID            string                     `json:"id"`
	Path          string                     `json:"path"`
	CanonicalPath string                     `json:"canonical_path"`
	BackingPath   string                     `json:"backing_path,omitempty"`
	MountPoint    string                     `json:"mount_point"`
	FSType        string                     `json:"fs_type,omitempty"`
	FSUUID        string                     `json:"fs_uuid,omitempty"`
	Dev           uint64                     `json:"dev,omitempty"`
	Ino           uint64                     `json:"ino,omitempty"`
	UID           uint32                     `json:"uid,omitempty"`
	GID           uint32                     `json:"gid,omitempty"`
	Mode          uint32                     `json:"mode,omitempty"`
	Source        string                     `json:"source"`
	State         string                     `json:"state"`
	Suppressed    bool                       `json:"suppressed,omitempty"`
	CreatedAt     time.Time                  `json:"created_at"`
	UpdatedAt     time.Time                  `json:"updated_at"`
	LastError     string                     `json:"last_error,omitempty"`
	Unknown       map[string]json.RawMessage `json:"-"`
}

// Registry is the persistent protected-folder document. Unknown fields are
// preserved on save; a newer or corrupt revision is loaded read-only.
type Registry struct {
	DataRevision int                        `json:"data_revision"`
	Folders      map[string]Folder          `json:"folders"`
	Unknown      map[string]json.RawMessage `json:"-"`
	ReadOnly     bool                       `json:"-"`
	LoadError    error                      `json:"-"`
}

func NewRegistry() *Registry {
	return &Registry{DataRevision: RegistryRevision, Folders: map[string]Folder{}}
}

// RegistryPath resolves the host-local registry under XDG_STATE_HOME.
func RegistryPath(stateDir string) string {
	if strings.TrimSpace(stateDir) == "" {
		stateHome := strings.TrimSpace(os.Getenv("XDG_STATE_HOME"))
		if stateHome == "" || !filepath.IsAbs(stateHome) {
			home, err := os.UserHomeDir()
			if err != nil {
				home = filepath.Join(os.Getenv("HOME"), ".local")
			}
			stateHome = filepath.Join(home, ".local", "state")
		}
		stateDir = filepath.Join(stateHome, "watchlistd")
	}
	return filepath.Join(stateDir, RegistryFilename)
}

func knownFolderKeys() map[string]struct{} {
	return map[string]struct{}{
		"id": {}, "path": {}, "canonical_path": {}, "backing_path": {}, "mount_point": {},
		"fs_type": {}, "fs_uuid": {}, "dev": {}, "ino": {}, "uid": {}, "gid": {}, "mode": {},
		"source": {}, "state": {}, "suppressed": {}, "created_at": {}, "updated_at": {},
		"last_error": {},
	}
}

func knownRegistryKeys() map[string]struct{} {
	return map[string]struct{}{"data_revision": {}, "folders": {}}
}

func decodeRevision(raw map[string]json.RawMessage) (int, bool) {
	value, ok := raw["data_revision"]
	if !ok {
		return 0, true
	}
	decoder := json.NewDecoder(bytes.NewReader(value))
	decoder.UseNumber()
	var decoded any
	if err := decoder.Decode(&decoded); err != nil {
		return int(^uint(0) >> 1), false
	}
	number, ok := decoded.(json.Number)
	if !ok {
		return int(^uint(0) >> 1), false
	}
	text := number.String()
	if text == "" {
		return int(^uint(0) >> 1), false
	}
	for _, char := range text {
		if char < '0' || char > '9' {
			return int(^uint(0) >> 1), false
		}
	}
	parsed, err := strconv.ParseInt(text, 10, 64)
	if err != nil || parsed < 0 || parsed > int64(^uint(0)>>1) {
		return int(^uint(0) >> 1), false
	}
	return int(parsed), true
}

func unknownFields(raw map[string]json.RawMessage, known map[string]struct{}) map[string]json.RawMessage {
	var unknown map[string]json.RawMessage
	for key, value := range raw {
		if _, ok := known[key]; ok {
			continue
		}
		if unknown == nil {
			unknown = map[string]json.RawMessage{}
		}
		unknown[key] = value
	}
	return unknown
}

// LoadRegistry reads the registry without ever replacing unreadable or newer
// data with defaults. Missing files start a fresh revision-1 registry; legacy
// files without a revision migrate to revision 1 on the next save.
func LoadRegistry(path string) *Registry {
	registry := NewRegistry()
	data, err := os.ReadFile(path)
	if err != nil {
		if !errors.Is(err, os.ErrNotExist) {
			registry.ReadOnly = true
			registry.LoadError = fmt.Errorf("%w: %w", ErrRegistryCorrupt, err)
		}
		return registry
	}
	var raw map[string]json.RawMessage
	if err := json.Unmarshal(data, &raw); err != nil {
		registry.ReadOnly = true
		registry.LoadError = fmt.Errorf("%w: %w", ErrRegistryCorrupt, err)
		return registry
	}
	revision, valid := decodeRevision(raw)
	if !valid || revision > RegistryRevision {
		registry.ReadOnly = true
		if !valid {
			registry.LoadError = fmt.Errorf("%w: invalid data_revision", ErrRegistryCorrupt)
		} else {
			registry.LoadError = fmt.Errorf("%w: future revision %d (supported %d)", ErrRegistryReadOnly, revision, RegistryRevision)
		}
	}
	if revision == 0 {
		revision = RegistryRevision
	}
	var document struct {
		Folders map[string]json.RawMessage `json:"folders"`
	}
	if err := json.Unmarshal(data, &document); err != nil {
		registry.ReadOnly = true
		registry.LoadError = fmt.Errorf("%w: %w", ErrRegistryCorrupt, err)
		return registry
	}
	registry.DataRevision = revision
	registry.Unknown = unknownFields(raw, knownRegistryKeys())
	folderKnown := knownFolderKeys()
	for id, rawFolder := range document.Folders {
		var folder Folder
		if err := json.Unmarshal(rawFolder, &folder); err != nil {
			registry.ReadOnly = true
			registry.LoadError = fmt.Errorf("%w: folder %s: %w", ErrRegistryCorrupt, id, err)
			return registry
		}
		if folder.ID == "" {
			folder.ID = id
		}
		var folderFields map[string]json.RawMessage
		_ = json.Unmarshal(rawFolder, &folderFields)
		folder.Unknown = unknownFields(folderFields, folderKnown)
		registry.Folders[id] = folder
	}
	return registry
}

// Save writes the registry atomically under its advisory lock while preserving
// unknown top-level and per-folder fields.
func (r *Registry) Save(path string) error {
	if r.ReadOnly {
		if r.LoadError != nil {
			return r.LoadError
		}
		return ErrRegistryReadOnly
	}
	release, err := filelock.LockPaths(path + ".lock")
	if err != nil {
		return fmt.Errorf("lock protected-folder registry: %w", err)
	}
	defer release()

	top := make(map[string]json.RawMessage, len(r.Unknown)+2)
	maps.Copy(top, r.Unknown)
	revision, err := json.Marshal(RegistryRevision)
	if err != nil {
		return err
	}
	top["data_revision"] = revision

	folders := make(map[string]json.RawMessage, len(r.Folders))
	for id, folder := range r.Folders {
		encoded, encodeErr := json.Marshal(folder)
		if encodeErr != nil {
			return fmt.Errorf("encode protected folder %s: %w", id, encodeErr)
		}
		var known map[string]json.RawMessage
		if unmarshalErr := json.Unmarshal(encoded, &known); unmarshalErr != nil {
			return unmarshalErr
		}
		merged := make(map[string]json.RawMessage, len(folder.Unknown)+len(known))
		maps.Copy(merged, folder.Unknown)
		maps.Copy(merged, known)
		raw, marshalErr := json.Marshal(merged)
		if marshalErr != nil {
			return marshalErr
		}
		folders[id] = raw
	}
	encodedFolders, err := json.Marshal(folders)
	if err != nil {
		return err
	}
	top["folders"] = encodedFolders
	encoded, err := json.MarshalIndent(top, "", "  ")
	if err != nil {
		return err
	}
	encoded = append(encoded, '\n')
	if err := omnitray.WriteFileAtomic(path, encoded, 0o600); err != nil {
		return fmt.Errorf("write protected-folder registry: %w", err)
	}
	r.DataRevision = RegistryRevision
	return nil
}

func newFolderID() (string, error) {
	var raw [16]byte
	if err := randomRead(raw[:]); err != nil {
		return "", err
	}
	return fmt.Sprintf("%x", raw[:]), nil
}
