package ui

import (
	"testing"

	"github.com/actions-bot-builder/dotfiles/style-debugger-wails-fluidui/internal/services"
	"github.com/actions-bot-builder/dotfiles/style-debugger-wails-fluidui/internal/tokens"
	"github.com/wailsapp/wails/v3/pkg/fluidui"
	"github.com/wailsapp/wails/v3/pkg/fluidui/syntax"
)

func buildTestShell(t *testing.T) (*Shell, *fluidui.UI) {
	t.Helper()
	state := NewAppState(services.NewGalleryService(), nil, services.DefaultSession())
	shell := NewShell(state, HostActions{})
	appUI := fluidui.NewUI()
	if err := appUI.AddTree(shell.Build()); err != nil {
		t.Fatalf("AddTree failed: %v", err)
	}
	shell.ui = appUI
	return shell, appUI
}

func TestViewsAndDelegatesUseThreeResizablePanels(t *testing.T) {
	_, appUI := buildTestShell(t)
	if err := appUI.SetTabsValue("gallery-tabs", "views"); err != nil {
		t.Fatal(err)
	}
	if err := appUI.Layout(fluidui.Rect{W: 1280, H: 760}); err != nil {
		t.Fatal(err)
	}

	for _, id := range []string{"views-list-panel", "views-card-panel", "views-tree-panel"} {
		bounds, ok := appUI.Bounds(id)
		if !ok || bounds.W < 200 || bounds.H < 300 {
			t.Fatalf("%s bounds = %+v, present=%t; expected a usable resizable pane", id, bounds, ok)
		}
	}
}

func TestEditorLanguageChangesSyntaxHighlighter(t *testing.T) {
	_, appUI := buildTestShell(t)
	if err := appUI.SetTabsValue("gallery-tabs", "editor"); err != nil {
		t.Fatal(err)
	}
	editor, ok := appUI.Lookup("code-editor")
	if !ok {
		t.Fatal("editor was not registered")
	}
	if editor.Syntax != syntax.Go || !editor.LineNumbers {
		t.Fatalf("initial editor state: present=%t syntax=%q line-numbers=%t", ok, editor.Syntax, editor.LineNumbers)
	}
	appUI.Dispatch(fluidui.Event{Type: fluidui.Change, ID: "editor-language", Value: "Python"})
	if editor.Syntax != syntax.Python {
		t.Fatalf("editor syntax after language change = %q, want %q", editor.Syntax, syntax.Python)
	}
}

func TestCodeEditorWhitespaceOverlayTracksEditorBounds(t *testing.T) {
	_, appUI := buildTestShell(t)
	if err := appUI.SetTabsValue("gallery-tabs", "editor"); err != nil {
		t.Fatal(err)
	}
	if err := appUI.Layout(fluidui.Rect{W: 1280, H: 760}); err != nil {
		t.Fatal(err)
	}
	editorBounds, editorOK := appUI.Bounds("code-editor")
	overlayBounds, overlayOK := appUI.Bounds("code-editor-whitespace")
	overlay, overlayRegistered := appUI.Lookup("code-editor-whitespace")
	if !editorOK || !overlayOK || !overlayRegistered || !overlay.Inert {
		t.Fatalf("editor/overlay registration: editor=%t overlay=%t inert-overlay=%t",
			editorOK, overlayOK, overlayRegistered && overlay.Inert)
	}
	if editorBounds != overlayBounds {
		t.Fatalf("whitespace overlay bounds = %+v; editor bounds = %+v", overlayBounds, editorBounds)
	}
}

func TestDestructiveDialogHasDestructiveConfirmation(t *testing.T) {
	_, appUI := buildTestShell(t)
	button, ok := appUI.Lookup("destructive-dialog-confirm")
	if !ok || button.Variant != fluidui.Destructive {
		t.Fatalf("destructive confirmation: present=%t variant=%v", ok, button.Variant)
	}
	if _, ok := appUI.Lookup("destructive-dialog"); !ok {
		t.Fatal("destructive dialog is not registered")
	}
}

func TestStandardPasswordLineEditIsProtected(t *testing.T) {
	_, appUI := buildTestShell(t)
	password, ok := appUI.Lookup("standard-password-input")
	if !ok || !password.Password {
		t.Fatalf("password line edit: present=%t protected=%t", ok, password != nil && password.Password)
	}
}

func TestLineEditCaretUsesReadableHeight(t *testing.T) {
	appUI := fluidui.NewUI()
	if err := appUI.AddTree(qLineEdit(fluidui.NewInput(fluidui.InputProps{})).ID("line-edit")); err != nil {
		t.Fatal(err)
	}
	if err := appUI.Layout(fluidui.Rect{W: 240, H: qLineEditHeight}); err != nil {
		t.Fatal(err)
	}

	bounds, ok := appUI.Bounds("line-edit")
	if !ok || bounds.H != qLineEditHeight {
		t.Fatalf("line-edit bounds = %+v, present=%t; expected height %.1f", bounds, ok, qLineEditHeight)
	}
	caret, ok := appUI.CaretBounds("line-edit")
	if !ok || caret.H < tokens.GeometryBaseFontPx+2 {
		t.Fatalf("line-edit caret = %+v, present=%t; expected at least %.1f px", caret, ok, tokens.GeometryBaseFontPx+2)
	}
}
