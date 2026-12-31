// Settings service and session state for the Wails app.

package services

import (
	"encoding/json"
	"fmt"
	"os"
	"path/filepath"
)

// Session is the small amount of state that outlives a window: the last page,
// the theme choice, the score the contrast page was left on and the window
// geometry. Everything else is transient UI state and belongs to Svelte.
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

// DefaultSession is also the fallback for a missing or unreadable file: a
// gallery that refuses to open because its preferences are corrupt is worse
// than one that opens on the first page.
func DefaultSession() Session {
	return Session{
		Page:   "standard",
		Theme:  "dark",
		Score:  7.25,
		Width:  1440,
		Height: 920,
	}
}

// SettingsService persists the session under the user's config directory.
type SettingsService struct {
	path string
}

// NewSettingsService resolves ~/.config/commonui-gallery/session.json (or the
// platform equivalent) and makes sure its directory exists.
func NewSettingsService() (*SettingsService, error) {
	configDir, err := os.UserConfigDir()
	if err != nil {
		return nil, fmt.Errorf("resolve user config directory: %w", err)
	}
	service := &SettingsService{path: filepath.Join(configDir, "commonui-gallery", "session.json")}
	if err := os.MkdirAll(filepath.Dir(service.path), 0o755); err != nil {
		return nil, fmt.Errorf("create settings directory: %w", err)
	}
	return service, nil
}

func newSettingsServiceAt(path string) *SettingsService {
	return &SettingsService{path: path}
}

// Get returns the stored session. A missing file is the defaults, not an error;
// a corrupt file is reported so the caller can log it, and the defaults are
// still returned.
func (s *SettingsService) Get() (Session, error) {
	session := DefaultSession()

	raw, err := os.ReadFile(s.path)
	if err != nil {
		if os.IsNotExist(err) {
			return session, nil
		}
		return session, fmt.Errorf("read %s: %w", s.path, err)
	}

	if err := json.Unmarshal(raw, &session); err != nil {
		return DefaultSession(), fmt.Errorf("parse %s: %w", s.path, err)
	}
	return normalise(session), nil
}

// Save writes the session atomically: a half-written preferences file would
// reset the geometry on the next start.
func (s *SettingsService) Save(next Session) error {
	session := normalise(next)

	payload, err := json.MarshalIndent(session, "", "  ")
	if err != nil {
		return fmt.Errorf("encode session: %w", err)
	}
	payload = append(payload, '\n')

	if err := os.MkdirAll(filepath.Dir(s.path), 0o755); err != nil {
		return fmt.Errorf("create settings directory: %w", err)
	}
	temp, err := os.CreateTemp(filepath.Dir(s.path), "session-*.json")
	if err != nil {
		return fmt.Errorf("create temporary settings file: %w", err)
	}
	tempName := temp.Name()
	defer func() { _ = os.Remove(tempName) }()

	if _, err := temp.Write(payload); err != nil {
		_ = temp.Close()
		return fmt.Errorf("write temporary settings file: %w", err)
	}
	if err := temp.Close(); err != nil {
		return fmt.Errorf("close temporary settings file: %w", err)
	}
	if err := os.Chmod(tempName, 0o644); err != nil {
		return fmt.Errorf("set settings permissions: %w", err)
	}
	if err := os.Rename(tempName, s.path); err != nil {
		return fmt.Errorf("replace %s: %w", s.path, err)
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
