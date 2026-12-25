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
		for _, page := range []struct {
			tab, id string
		}{
			{"standard", "page-standard"},
			{"views", "page-views"},
			{"components", "page-components"},
			{"dialogs", "page-dialogs"},
			{"ratings", "page-ratings"},
			{"theme", "page-theme"},
			{"editor", "page-editor"},
		} {
			if err := appUI.SetTabsValue("gallery-tabs", page.tab); err != nil {
				t.Fatalf("SetTabsValue(%q) failed: %v", page.tab, err)
			}
			if err := appUI.Layout(fluidui.Rect{W: size.w, H: size.h}); err != nil {
				t.Fatalf("Layout(%vx%v, %s) failed: %v", size.w, size.h, page.tab, err)
			}

			root, ok := appUI.Lookup("style-debugger-root")
			if !ok {
				t.Fatal("root widget not registered")
			}
			if root.Bounds.W != size.w || root.Bounds.H != size.h {
				t.Fatalf("root bounds = %+v, want %vx%v", root.Bounds, size.w, size.h)
			}
			tabs, ok := appUI.Bounds("gallery-tabs")
			if !ok || tabs.W < size.w-32 || tabs.H < size.h*0.8 {
				t.Fatalf("tabs bounds = %+v, want to fill the %vx%v window", tabs, size.w, size.h)
			}
			panel, ok := appUI.Bounds("gallery-tabs::panel:" + page.tab)
			if !ok || panel.W < tabs.W-2 || panel.H < tabs.H-48 {
				t.Fatalf("%s panel bounds = %+v, want to fill tabs bounds %+v", page.tab, panel, tabs)
			}
			pageBounds, ok := appUI.Bounds(page.id)
			if !ok || pageBounds.W < panel.W-2 || pageBounds.H < panel.H-2 {
				t.Fatalf("%s bounds = %+v, want to fill panel bounds %+v", page.id, pageBounds, panel)
			}
			if page.tab == "components" {
				master, masterOK := appUI.Bounds("components-master-panel")
				detail, detailOK := appUI.Bounds("components-detail-panel")
				if !masterOK || !detailOK || master.W < panel.W*0.2 || detail.W < panel.W*0.4 || detail.X < master.X+master.W-2 {
					t.Fatalf("component split bounds master=%+v detail=%+v, want two expanding adjacent panels within %+v", master, detail, panel)
				}
				for _, control := range []struct {
					id        string
					minWidth  float64
					minHeight float64
				}{
					{"components-record-list", master.W * 0.7, 90},
					{"components-suggested-tags", detail.W * 0.7, 20},
					{"components-notes-split", detail.W * 0.7, 180},
					{"components-search-list", detail.W * 0.7, 100},
				} {
					bounds, ok := appUI.Bounds(control.id)
					if !ok || bounds.W < control.minWidth || bounds.H < control.minHeight {
						t.Fatalf("%s bounds = %+v, want at least %vx%v", control.id, bounds, control.minWidth, control.minHeight)
					}
				}
			}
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
	state.Navigate("dialogs")
	if !state.CanUndoNav() {
		t.Fatal("expected backward navigation history")
	}
	if !state.UndoNav() || state.Page.Get() != "components" {
		t.Fatalf("UndoNav page = %q, want components", state.Page.Get())
	}
	if !state.RedoNav() || state.Page.Get() != "dialogs" {
		t.Fatalf("RedoNav page = %q, want dialogs", state.Page.Get())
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

func TestRemovedMatrixPageOpensComponentsForSavedSessions(t *testing.T) {
	session := services.DefaultSession()
	session.Page = "matrix"
	state := NewAppState(services.NewGalleryService(), nil, session)
	if got := state.Page.Get(); got != "components" {
		t.Fatalf("saved matrix page resolved to %q, want components", got)
	}
}
