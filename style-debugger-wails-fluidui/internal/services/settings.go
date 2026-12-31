// Settings service and session state for the FluidUI Style Debugger.

package services

import (
	"bytes"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"math"
	"os"
	"path/filepath"
	"syscall"
)

const currentSettingsSchema = 1

// Session is the small amount of state that outlives a window.
type Session struct {
	Page   string  `json:"page"`
	Theme  string  `json:"theme"`
	Score  float64 `json:"score"`
	Width  int     `json:"width"`
	Height int     `json:"height"`
}

var galleryPages = map[string]bool{
	"standard":   true,
	"views":      true,
	"components": true,
	"matrix":     true,
	"dialogs":    true,
	"ratings":    true,
	"theme":      true,
	"editor":     true,
}

// DefaultSession returns safe fallback preferences.
func DefaultSession() Session {
	return Session{
		Page:   "standard",
		Theme:  "dark",
		Score:  7.25,
		Width:  1440,
		Height: 920,
	}
}

// SettingsService persists the session under the app's config directory.
type SettingsService struct {
	path string
}

// NewSettingsService resolves the FluidUI debugger's XDG config file.
func NewSettingsService() (*SettingsService, error) {
	configDir, err := os.UserConfigDir()
	if err != nil {
		return nil, fmt.Errorf("resolve user config directory: %w", err)
	}
	service := &SettingsService{path: filepath.Join(configDir, "style-debugger-wails-fluidui", "session.json")}
	if err := os.MkdirAll(filepath.Dir(service.path), 0o755); err != nil {
		return nil, fmt.Errorf("create settings directory: %w", err)
	}
	return service, nil
}

func newSettingsServiceAt(path string) *SettingsService {
	return &SettingsService{path: path}
}

// Get loads known session fields, leaving unknown fields available for later writes.
func (s *SettingsService) Get() (Session, error) {
	session := DefaultSession()

	raw, err := os.ReadFile(s.path)
	if err != nil {
		if os.IsNotExist(err) {
			return session, nil
		}
		return session, fmt.Errorf("read %s: %w", s.path, err)
	}

	if _, err := decodeSettingsDocument(raw); err != nil {
		return session, fmt.Errorf("parse %s: %w", s.path, err)
	}
	if err := json.Unmarshal(raw, &session); err != nil {
		return DefaultSession(), fmt.Errorf("parse session fields in %s: %w", s.path, err)
	}
	return normalise(session), nil
}

// Save atomically updates known fields while preserving unknown data and revisions.
func (s *SettingsService) Save(next Session) error {
	return withSettingsLock(s.path+".lock", func() error {
		document, revision, err := readSettingsDocument(s.path)
		if err != nil && !errors.Is(err, os.ErrNotExist) {
			return err
		}
		if errors.Is(err, os.ErrNotExist) {
			document = make(map[string]json.RawMessage)
			revision = 0
		}
		if revision > currentSettingsSchema {
			return fmt.Errorf("refusing to overwrite settings with schema_version %d", revision)
		}

		session := normalise(next)
		for name, value := range map[string]any{
			"page":   session.Page,
			"theme":  session.Theme,
			"score":  session.Score,
			"width":  session.Width,
			"height": session.Height,
		} {
			encoded, err := json.Marshal(value)
			if err != nil {
				return fmt.Errorf("encode session field %q: %w", name, err)
			}
			document[name] = encoded
		}
		document["schema_version"] = json.RawMessage(fmt.Sprintf("%d", currentSettingsSchema))

		payload, err := json.MarshalIndent(document, "", "  ")
		if err != nil {
			return fmt.Errorf("encode settings: %w", err)
		}
		payload = append(payload, '\n')
		return writeSettingsAtomically(s.path, payload)
	})
}

func readSettingsDocument(path string) (map[string]json.RawMessage, int, error) {
	raw, err := os.ReadFile(path)
	if err != nil {
		return nil, 0, fmt.Errorf("read %s: %w", path, err)
	}
	document, err := decodeSettingsDocument(raw)
	if err != nil {
		return nil, 0, fmt.Errorf("parse %s: %w", path, err)
	}
	return document, settingsRevision(document), nil
}

func decodeSettingsDocument(raw []byte) (map[string]json.RawMessage, error) {
	var document map[string]json.RawMessage
	if err := json.Unmarshal(raw, &document); err != nil {
		return nil, err
	}
	if document == nil {
		return nil, fmt.Errorf("expected a JSON object")
	}
	return document, nil
}

func settingsRevision(document map[string]json.RawMessage) int {
	raw, exists := document["schema_version"]
	if !exists {
		return 0
	}
	decoder := json.NewDecoder(bytes.NewReader(raw))
	decoder.UseNumber()
	var value any
	if err := decoder.Decode(&value); err != nil {
		return math.MaxInt
	}
	number, ok := value.(json.Number)
	if !ok {
		return math.MaxInt
	}
	revision, err := number.Int64()
	if err != nil || revision < 0 || revision > int64(math.MaxInt) {
		return math.MaxInt
	}
	return int(revision)
}

func withSettingsLock(lockPath string, operation func() error) (err error) {
	if err := os.MkdirAll(filepath.Dir(lockPath), 0o755); err != nil {
		return fmt.Errorf("create settings directory: %w", err)
	}
	lock, err := os.OpenFile(lockPath, os.O_CREATE|os.O_RDWR, 0o600)
	if err != nil {
		return fmt.Errorf("open settings lock: %w", err)
	}
	if err := syscall.Flock(int(lock.Fd()), syscall.LOCK_EX); err != nil {
		_ = lock.Close()
		return fmt.Errorf("lock settings: %w", err)
	}
	defer func() {
		if unlockErr := syscall.Flock(int(lock.Fd()), syscall.LOCK_UN); unlockErr != nil && err == nil {
			err = fmt.Errorf("unlock settings: %w", unlockErr)
		}
		if closeErr := lock.Close(); closeErr != nil && err == nil {
			err = fmt.Errorf("close settings lock: %w", closeErr)
		}
	}()
	return operation()
}

func writeSettingsAtomically(path string, payload []byte) error {
	dir := filepath.Dir(path)
	if err := os.MkdirAll(dir, 0o755); err != nil {
		return fmt.Errorf("create settings directory: %w", err)
	}
	temp, err := os.CreateTemp(dir, "session-*.json")
	if err != nil {
		return fmt.Errorf("create temporary settings file: %w", err)
	}
	tempName := temp.Name()
	defer func() { _ = os.Remove(tempName) }()

	if _, err := io.Copy(temp, bytes.NewReader(payload)); err != nil {
		_ = temp.Close()
		return fmt.Errorf("write temporary settings file: %w", err)
	}
	if err := temp.Sync(); err != nil {
		_ = temp.Close()
		return fmt.Errorf("sync temporary settings file: %w", err)
	}
	if err := temp.Close(); err != nil {
		return fmt.Errorf("close temporary settings file: %w", err)
	}
	if err := os.Rename(tempName, path); err != nil {
		return fmt.Errorf("replace %s: %w", path, err)
	}
	directory, err := os.Open(dir)
	if err != nil {
		return fmt.Errorf("open settings directory for sync: %w", err)
	}
	defer func() { _ = directory.Close() }()
	if err := directory.Sync(); err != nil {
		return fmt.Errorf("sync settings directory: %w", err)
	}
	return nil
}

func normalise(session Session) Session {
	defaults := DefaultSession()

	if !galleryPages[session.Page] {
		session.Page = defaults.Page
	}
	if session.Theme != "dark" && session.Theme != "light" {
		session.Theme = defaults.Theme
	}
	if session.Score < 0 || session.Score > 10 || session.Score != session.Score {
		session.Score = defaults.Score
	}
	if session.Width < 640 || session.Width > 4096 {
		session.Width = defaults.Width
	}
	if session.Height < 480 || session.Height > 2160 {
		session.Height = defaults.Height
	}
	return session
}
