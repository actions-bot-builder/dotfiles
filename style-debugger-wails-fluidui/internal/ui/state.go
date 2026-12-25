package ui

import (
	"fmt"
	"time"

	"github.com/actions-bot-builder/dotfiles/style-debugger-wails-fluidui/internal/domain"
	"github.com/actions-bot-builder/dotfiles/style-debugger-wails-fluidui/internal/services"
	"github.com/actions-bot-builder/dotfiles/style-debugger-wails-fluidui/internal/theme"
	"github.com/wailsapp/wails/v3/pkg/fluidui"
)

// IssueEntry represents one reported warning or error in IssuesDialog.
type IssueEntry struct {
	Key      string
	Severity string // "warning" | "error"
	Summary  string
	Detail   string
	Count    int
	LastSeen string
}

// AppState owns all reactive Properties and persistent services shared across pages.
type AppState struct {
	Gallery  *services.GalleryService
	Settings *services.SettingsService
	Stats    domain.Stats

	Page        *fluidui.Property[string]
	Dark        *fluidui.Property[bool]
	ThemeConfig *fluidui.Property[theme.Config]
	Baseline    theme.Config
	Score       *fluidui.Property[float64]
	Status      *fluidui.Property[string]
	Issues      *fluidui.Property[[]IssueEntry]

	historyPast   []string
	historyFuture []string
	issueSeq      int
	width         int
	height        int
}

// NewAppState initializes reactive state from services and session defaults.
func NewAppState(gallery *services.GalleryService, settings *services.SettingsService, session services.Session) *AppState {
	if gallery == nil {
		gallery = services.NewGalleryService()
	}
	base := theme.DefaultConfig()
	return &AppState{
		Gallery:     gallery,
		Settings:    settings,
		Stats:       gallery.Stats(),
		Page:        fluidui.NewProperty(session.Page),
		Dark:        fluidui.NewProperty(session.Theme != "light"),
		ThemeConfig: fluidui.NewProperty(base.Clone()),
		Baseline:    base,
		Score:       fluidui.NewProperty(session.Score),
		Status:      fluidui.NewProperty("Ready"),
		Issues:      fluidui.NewProperty([]IssueEntry{}),
		width:       session.Width,
		height:      session.Height,
	}
}

// Navigate switches active tab and records undo/redo navigation history.
func (s *AppState) Navigate(page string) {
	current := s.Page.Get()
	if current == page {
		return
	}
	if len(s.historyPast) >= 50 {
		s.historyPast = s.historyPast[1:]
	}
	s.historyPast = append(s.historyPast, current)
	s.historyFuture = nil
	s.Page.Set(page)
	if err := s.SaveSession(); err != nil {
		s.Status.Set("Settings not saved: " + err.Error())
	}
}

// UndoNav moves back through tab history.
func (s *AppState) UndoNav() bool {
	if len(s.historyPast) == 0 {
		return false
	}
	prev := s.historyPast[len(s.historyPast)-1]
	s.historyPast = s.historyPast[:len(s.historyPast)-1]
	s.historyFuture = append(s.historyFuture, s.Page.Get())
	s.Page.Set(prev)
	return true
}

// RedoNav moves forward through tab history.
func (s *AppState) RedoNav() bool {
	if len(s.historyFuture) == 0 {
		return false
	}
	next := s.historyFuture[len(s.historyFuture)-1]
	s.historyFuture = s.historyFuture[:len(s.historyFuture)-1]
	s.historyPast = append(s.historyPast, s.Page.Get())
	s.Page.Set(next)
	return true
}

// CanUndoNav reports whether backward navigation is available.
func (s *AppState) CanUndoNav() bool { return len(s.historyPast) > 0 }

// CanRedoNav reports whether forward navigation is available.
func (s *AppState) CanRedoNav() bool { return len(s.historyFuture) > 0 }

// AddSampleIssue appends a synthetic warning or error for the Issues workflow.
func (s *AppState) AddSampleIssue(severity string) {
	s.issueSeq++
	summary := "Some artwork is missing"
	detail := "Artwork could not be found for three items."
	if severity == "error" {
		summary = "Metadata unavailable"
		detail = "The catalog could not be reached. Try again."
	}
	next := append([]IssueEntry{}, s.Issues.Get()...)
	next = append(next, IssueEntry{
		Key:      fmt.Sprintf("issue_%d", s.issueSeq),
		Severity: severity,
		Summary:  summary,
		Detail:   detail,
		Count:    1,
		LastSeen: time.Now().UTC().Format(time.RFC3339),
	})
	s.Issues.Set(next)
	s.Status.Set("Issue added")
}

// ClearIssues empties the recorded issue list.
func (s *AppState) ClearIssues() {
	s.Issues.Set([]IssueEntry{})
	s.Status.Set("Issues cleared")
}

// SaveSession persists the current page, theme mode, score, and window size.
func (s *AppState) SaveSession() error {
	if s.Settings == nil {
		return nil
	}
	mode := "dark"
	if !s.Dark.Get() {
		mode = "light"
	}
	return s.Settings.Save(services.Session{
		Page:   s.Page.Get(),
		Theme:  mode,
		Score:  s.Score.Get(),
		Width:  s.width,
		Height: s.height,
	})
}
