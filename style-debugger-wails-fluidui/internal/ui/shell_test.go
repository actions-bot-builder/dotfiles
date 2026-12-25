package ui

import (
	"testing"

	"github.com/actions-bot-builder/dotfiles/style-debugger-wails-fluidui/internal/services"
	"github.com/wailsapp/wails/v3/pkg/fluidui"
)

func TestShellBuildsAndLaysOutAtDesktopAndMinimumSizes(t *testing.T) {
	state := NewAppState(services.NewGalleryService(), nil, services.DefaultSession())
	shell := NewShell(state, HostActions{})

	appUI := fluidui.NewUI()
	if err := appUI.AddTree(shell.Build()); err != nil {
		t.Fatalf("AddTree failed: %v", err)
	}

	for _, size := range []struct{ w, h float64 }{
		{1440, 920},
		{960, 600},
	} {
		if err := appUI.Layout(fluidui.Rect{W: size.w, H: size.h}); err != nil {
			t.Fatalf("Layout(%vx%v) failed: %v", size.w, size.h, err)
		}
		root, ok := appUI.Lookup("style-debugger-root")
		if !ok {
			t.Fatal("root widget not registered")
		}
		if root.Bounds.W != size.w || root.Bounds.H != size.h {
			t.Fatalf("root bounds = %+v, want %vx%v", root.Bounds, size.w, size.h)
		}
		tabs, ok := appUI.Lookup("gallery-tabs")
		if !ok || tabs.Bounds.W <= 0 || tabs.Bounds.H <= 0 {
			t.Fatalf("tabs bounds invalid: %+v", tabs)
		}
	}
}

func TestShellNavigationHistoryIssuesAndDialogs(t *testing.T) {
	state := NewAppState(services.NewGalleryService(), nil, services.DefaultSession())
	shell := NewShell(state, HostActions{})

	appUI := fluidui.NewUI()
	if err := appUI.AddTree(shell.Build()); err != nil {
		t.Fatalf("AddTree failed: %v", err)
	}

	state.Navigate("components")
	state.Navigate("matrix")
	if !state.CanUndoNav() {
		t.Fatal("expected backward navigation history")
	}
	if !state.UndoNav() || state.Page.Get() != "components" {
		t.Fatalf("UndoNav page = %q, want components", state.Page.Get())
	}
	if !state.RedoNav() || state.Page.Get() != "matrix" {
		t.Fatalf("RedoNav page = %q, want matrix", state.Page.Get())
	}

	state.AddSampleIssue("warning")
	state.AddSampleIssue("error")
	if len(state.Issues.Get()) != 2 {
		t.Fatalf("expected 2 issues, got %d", len(state.Issues.Get()))
	}
	state.ClearIssues()
	if len(state.Issues.Get()) != 0 {
		t.Fatalf("expected 0 issues after clear, got %d", len(state.Issues.Get()))
	}

	if err := appUI.OpenOverlay("theme-editor-dialog"); err != nil {
		t.Fatalf("OpenOverlay theme-editor-dialog failed: %v", err)
	}
	dlg, ok := appUI.Lookup("theme-editor-dialog")
	if !ok || !dlg.Open {
		t.Fatalf("theme-editor-dialog did not open: %+v", dlg)
	}
	if err := appUI.CloseOverlay("theme-editor-dialog"); err != nil {
		t.Fatalf("CloseOverlay theme-editor-dialog failed: %v", err)
	}
	if dlg, _ := appUI.Lookup("theme-editor-dialog"); dlg.Open {
		t.Fatal("theme-editor-dialog did not close")
	}
}
