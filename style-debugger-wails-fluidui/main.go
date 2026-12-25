// Wails v3.2.0 FluidUI entry point for Style Debugger.

package main

import (
	_ "embed"
	"log"

	"github.com/actions-bot-builder/dotfiles/style-debugger-wails-fluidui/internal/services"
	"github.com/actions-bot-builder/dotfiles/style-debugger-wails-fluidui/internal/ui"
	"github.com/wailsapp/wails/v3/pkg/application"
	"github.com/wailsapp/wails/v3/pkg/fluidui"
	"github.com/wailsapp/wails/v3/pkg/fluidui/skins"
	"github.com/wailsapp/wails/v3/pkg/fluidui/window"
)

//go:embed views/themes/kanagawa-wave.theme.json
var kanagawaThemeJSON []byte

func main() {
	gallery := services.NewGalleryService()
	settings, err := services.NewSettingsService()
	if err != nil {
		log.Fatalf("settings: %v", err)
	}
	session, err := settings.Get()
	if err != nil {
		log.Printf("settings: using defaults: %v", err)
	}

	family, err := skins.ParseTheme("kanagawa-wave", kanagawaThemeJSON)
	if err != nil {
		log.Fatalf("theme: %v", err)
	}

	var app *application.App
	state := ui.NewAppState(gallery, settings, session)
	shell := ui.NewShell(state, ui.HostActions{
		OpenURL: func(rawURL string) {
			if app != nil {
				_ = app.Browser.OpenURL(rawURL)
			}
		},
		ChooseDirectory: func(title string) (string, error) {
			if app == nil {
				return "", nil
			}
			return app.Dialog.OpenFile().
				CanChooseDirectories(true).
				SetTitle(title).
				PromptForSingleSelection()
		},
		Quit: func() {
			if app != nil {
				app.Quit()
			}
		},
	})

	app = application.New(application.Options{
		Name:        "Style Debugger",
		Description: "CommonUI for Wails v3.2.0 FluidUI and Constructor",
		Mac: application.MacOptions{
			ApplicationShouldTerminateAfterLastWindowClosed: true,
		},
		OnShutdown: func() {
			if err := state.SaveSession(); err != nil {
				log.Printf("settings: %v", err)
			}
		},
	})

	app.Menu.Set(shell.BuildApplicationMenu(app))

	win := app.Window.NewFluidUIWindow(application.FluidUIWindowOptions{
		Name:               "main",
		Title:              "Style Debugger",
		Width:              session.Width,
		Height:             session.Height,
		MinWidth:           960,
		MinHeight:          600,
		UseApplicationMenu: true,
		Content: window.Content(
			func() fluidui.Element {
				return shell.Build()
			},
			window.Theme(family),
			window.WithView(func(v *window.View) {
				shell.AttachView(v)
			}),
		),
	})
	_ = win

	if err := app.Run(); err != nil {
		log.Fatal(err)
	}
}
