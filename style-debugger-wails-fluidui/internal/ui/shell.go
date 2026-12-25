package ui

import (
	"fmt"

	"github.com/actions-bot-builder/dotfiles/style-debugger-wails-fluidui/internal/theme"
	"github.com/actions-bot-builder/dotfiles/style-debugger-wails-fluidui/internal/tokens"
	"github.com/wailsapp/wails/v3/pkg/application"
	"github.com/wailsapp/wails/v3/pkg/fluidui"
	"github.com/wailsapp/wails/v3/pkg/fluidui/window"
)

// HostActions isolates native window/dialog calls so Shell stays testable headless.
type HostActions struct {
	OpenURL         func(url string)
	ChooseDirectory func(title string) (string, error)
	Quit            func()
}

// Shell builds the complete 8-tab Style Debugger window chrome and overlays.
type Shell struct {
	state   *AppState
	actions HostActions
	view    *window.View
	ui      *fluidui.UI
	toaster *fluidui.Toaster
}

// NewShell creates a Shell bound to state and host actions.
func NewShell(state *AppState, actions HostActions) *Shell {
	return &Shell{
		state:   state,
		actions: actions,
	}
}

// AttachView connects the live Wails FluidUI window view for theme & repaint updates.
func (sh *Shell) AttachView(v *window.View) {
	sh.view = v
	sh.ui = v.UI
	sh.applyTheme()
}

func (sh *Shell) applyTheme() {
	if sh.view == nil {
		return
	}
	sh.view.ShowTheme(theme.ToFluidUITheme(sh.state.ThemeConfig.Get(), sh.state.Dark.Get()))
	sh.view.Invalidate()
}

func (sh *Shell) invalidate() {
	if sh.view != nil {
		sh.view.Invalidate()
	}
}

func (sh *Shell) setStatus(msg string) {
	sh.state.Status.Set(msg)
	sh.invalidate()
}

func (sh *Shell) postToast(title, desc string, variant fluidui.Variant) {
	if sh.toaster != nil {
		if _, err := sh.toaster.Add(fluidui.ToastOptions{
			Title:       title,
			Description: desc,
			Variant:     variant,
		}); err != nil {
			sh.setStatus("Toast failed: " + err.Error())
			return
		}
	}
	sh.setStatus(title)
}

func (sh *Shell) openOverlay(id string) {
	if sh.ui != nil {
		_ = sh.ui.OpenOverlay(id)
		sh.invalidate()
	}
}

// BuildApplicationMenu returns the native File / Edit / Issues application menu.
func (sh *Shell) BuildApplicationMenu(app *application.App) *application.Menu {
	menu := app.NewMenu()

	fileMenu := menu.AddSubmenu("File")
	fileMenu.Add("Open Qt Desktop Services Docs").OnClick(func(*application.Context) {
		if sh.actions.OpenURL != nil {
			sh.actions.OpenURL("https://doc.qt.io/qt-6/qdesktopservices.html")
		}
	})
	fileMenu.Add("Reveal Home in File Manager").OnClick(func(*application.Context) {
		sh.setStatus("Reveal Home requested")
	})
	fileMenu.AddSeparator()
	fileMenu.Add("Component Debug Tree...").OnClick(func(*application.Context) {
		sh.openOverlay("debug-tree-dialog")
	})
	fileMenu.Add("Theme Editor...").OnClick(func(*application.Context) {
		sh.openOverlay("theme-editor-dialog")
	})
	fileMenu.AddSeparator()
	fileMenu.Add("Quit").OnClick(func(*application.Context) {
		if sh.actions.Quit != nil {
			sh.actions.Quit()
		}
	})

	editMenu := menu.AddSubmenu("Edit")
	editMenu.Add("Undo Navigation").OnClick(func(*application.Context) {
		if sh.state.UndoNav() {
			sh.invalidate()
		}
	})
	editMenu.Add("Redo Navigation").OnClick(func(*application.Context) {
		if sh.state.RedoNav() {
			sh.invalidate()
		}
	})

	issuesMenu := menu.AddSubmenu("Issues")
	issuesMenu.Add("Add warning").OnClick(func(*application.Context) {
		sh.state.AddSampleIssue("warning")
		sh.invalidate()
	})
	issuesMenu.Add("Add error").OnClick(func(*application.Context) {
		sh.state.AddSampleIssue("error")
		sh.invalidate()
	})
	issuesMenu.Add("View issues").OnClick(func(*application.Context) {
		sh.openOverlay("issues-dialog")
	})
	issuesMenu.Add("Clear Issues").OnClick(func(*application.Context) {
		sh.state.ClearIssues()
		sh.invalidate()
	})

	return menu
}

// Build constructs the retained root Element tree for the Style Debugger.
func (sh *Shell) Build() fluidui.Element {
	toolbar := sh.buildToolbar()
	tabs := fluidui.NewTabs(fluidui.TabsProps{
		Value: sh.state.Page.Get(),
		Items: []fluidui.TabItem{
			{Value: "standard", Text: "Standard Widgets", Children: []fluidui.Element{sh.buildStandardWidgetsPage()}},
			{Value: "views", Text: "Views & Delegates", Children: []fluidui.Element{sh.buildViewsDelegatesPage()}},
			{Value: "components", Text: "Components", Children: []fluidui.Element{sh.buildComponentsPage()}},
			{Value: "matrix", Text: "Component Matrix", Children: []fluidui.Element{sh.buildComponentMatrixPage()}},
			{Value: "dialogs", Text: "Dialogs & Toasts", Children: []fluidui.Element{sh.buildDialogsToastsPage()}},
			{Value: "ratings", Text: "Score Badges & Meters", Children: []fluidui.Element{sh.buildRatingsMetersPage()}},
			{Value: "theme", Text: "Theme & Contrast", Children: []fluidui.Element{sh.buildThemeContrastPage()}},
			{Value: "editor", Text: "Editor & Syntax", Children: []fluidui.Element{sh.buildEditorSyntaxPage()}},
		},
		OnChange: func(value string) {
			sh.state.Navigate(value)
			sh.invalidate()
		},
	}).ID("gallery-tabs").WithFlex(fluidui.FlexStyle{
		Direction: fluidui.Column,
		Grow:      1,
		MinHeight: fluidui.Px(0),
	})

	statusBar := sh.buildStatusBar()
	toaster := fluidui.NewToaster(fluidui.ToasterOptions{
		Position: fluidui.ToastBottomRight,
	}).ID("gallery-toaster").Into(&sh.toaster)

	shell := fluidui.NewFlex(fluidui.FlexStyle{
		Direction: fluidui.Column,
		Width:     fluidui.Percent(100),
		Height:    fluidui.Percent(100),
		Gap:       tokens.Space6,
		Padding:   fluidui.AllEdges(tokens.Space8),
	},
		toolbar,
		tabs,
		statusBar,
		toaster,
		sh.buildThemeEditorDialog(),
		sh.buildComponentDebugDialog(),
		sh.buildIssuesDialog(),
		sh.buildErrorDetailsDialog(),
		sh.buildShortcutHelpDialog(),
		sh.buildUiSettingsDialog(),
		sh.buildPreviewDialog(),
		sh.buildBasicDialog(),
	).ID("style-debugger-root")

	return shell
}

func (sh *Shell) buildToolbar() fluidui.Element {
	title := fluidui.NewText("Style Debugger", fluidui.TextProps{
		Size:   tokens.FontSizeTitle,
		Weight: tokens.FontWeightBold,
	}).ID("toolbar-title")

	spacer := fluidui.NewCustom(func(*fluidui.Renderer, fluidui.Rect) {}).
		WithFlex(fluidui.FlexStyle{Grow: 1})

	bar := fluidui.NewFlex(fluidui.FlexStyle{
		Direction:  fluidui.Row,
		AlignItems: fluidui.AlignCenter,
		Gap:        tokens.Space6,
		Padding:    fluidui.Edges{Top: tokens.Space4, Bottom: tokens.Space4, Left: tokens.Space8, Right: tokens.Space8},
		NoShrink:   true,
	},
		title,
		fluidui.NewButton("Undo", fluidui.ButtonProps{
			Variant: fluidui.Ghost,
			OnClick: func() {
				if sh.state.UndoNav() {
					sh.setStatus("Navigated back")
				}
			},
		}).ID("toolbar-undo"),
		fluidui.NewButton("Redo", fluidui.ButtonProps{
			Variant: fluidui.Ghost,
			OnClick: func() {
				if sh.state.RedoNav() {
					sh.setStatus("Navigated forward")
				}
			},
		}).ID("toolbar-redo"),
		fluidui.NewButton("Theme editor", fluidui.ButtonProps{
			Variant: fluidui.Secondary,
			Trigger: "theme-editor-dialog",
		}).ID("toolbar-theme-editor"),
		fluidui.NewButton("Debug tree", fluidui.ButtonProps{
			Variant: fluidui.Ghost,
			Trigger: "debug-tree-dialog",
		}).ID("toolbar-debug-tree"),
		fluidui.NewButton("Issues", fluidui.ButtonProps{
			Variant: fluidui.Ghost,
			Trigger: "issues-dialog",
		}).ID("toolbar-issues"),
		spacer,
		captionText("Dark mode"),
		fluidui.NewSwitch(fluidui.SwitchProps{
			Checked: sh.state.Dark.Get(),
			OnChange: func(on bool) {
				sh.state.Dark.Set(on)
				sh.applyTheme()
				if err := sh.state.SaveSession(); err != nil {
					sh.setStatus("Settings not saved: " + err.Error())
				}
			},
		}).ID("toolbar-dark-switch"),
	).ID("toolbar")
	bar.Widget.Paint = func(r *fluidui.Renderer, b fluidui.Rect) {
		r.Fill(b, tokens.RadiusSm, r.Theme.Card)
		r.Border(b, tokens.RadiusSm, tokens.GeometryBorderWidth, tokens.ColorBorderSubtle)
	}
	return bar
}

func (sh *Shell) buildStatusBar() fluidui.Element {
	statsLabel := fmt.Sprintf(
		"%d table rows · %d folders, %d tracks",
		sh.state.Stats.Rows,
		sh.state.Stats.Folders,
		sh.state.Stats.Tracks,
	)
	bar := fluidui.NewFlex(fluidui.FlexStyle{
		Direction:  fluidui.Row,
		AlignItems: fluidui.AlignCenter,
		Gap:        tokens.Space8,
		Height:     fluidui.Px(24),
		Padding:    fluidui.Edges{Left: tokens.Space8, Right: tokens.Space8},
		NoShrink:   true,
	},
		fluidui.Text("").BindText(sh.state.Status).FontSize(tokens.FontSizeXs).Grow(1),
		captionText(statsLabel),
	).ID("statusbar")
	bar.Widget.Paint = func(r *fluidui.Renderer, b fluidui.Rect) {
		r.Fill(b, tokens.RadiusXs, tokens.ColorSurfaceElevated)
		r.Border(b, tokens.RadiusXs, tokens.GeometryBorderWidth, tokens.ColorBorderSubtle)
	}
	return bar
}
