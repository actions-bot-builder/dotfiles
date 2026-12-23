// Wails application entry point.

package main

import (
	_ "embed"
	"log"
	"os"

	"github.com/actions-bot-builder/dotfiles/style-debugger-wails/internal/services"
	"github.com/wailsapp/wails/v3/pkg/application"
	"github.com/wailsapp/wails/v3/pkg/events"
)

func init() {
	// Keep GTK4 on Cairo and disable WebKitGTK GPU/JIT/Wasm buffers so the
	// embedded WebView avoids ~120+ MiB of Vulkan/Mesa and JIT allocations.
	for _, kv := range [][2]string{
		{"GSK_RENDERER", "cairo"},
		{"WEBKIT_DMABUF_RENDERER_FORCE_SHM", "1"},
		{"WEBKIT_DISABLE_COMPOSITING_MODE", "1"},
		{"JSC_useJIT", "false"},
		{"JSC_useDFGJIT", "false"},
		{"JSC_useFTLJIT", "false"},
		{"JSC_useWasm", "false"},
		{"MALLOC_ARENA_MAX", "1"},
		{"MALLOC_MMAP_THRESHOLD_", "131072"},
		{"MALLOC_TRIM_THRESHOLD_", "131072"},
	} {
		if _, ok := os.LookupEnv(kv[0]); !ok {
			_ = os.Setenv(kv[0], kv[1])
		}
	}
}

//go:embed style-debugger-wails.svg
var appIcon []byte

func main() {
	configurePlatformMemory()

	settings, err := services.NewSettingsService()
	if err != nil {
		log.Fatalf("settings: %v", err)
	}
	session, err := settings.Get()
	if err != nil {
		log.Printf("settings: using defaults: %v", err)
	}

	app := application.New(application.Options{
		Name:        "Style Debugger",
		Description: "CommonUI for Wails v3: the style debugger's gallery in Svelte 5",
		Services: []application.Service{
			application.NewService(services.NewGalleryService()),
			application.NewService(settings),
		},
		Assets: application.AssetOptions{
			Handler: application.AssetFileServerFS(assets),
		},
		Mac: application.MacOptions{
			ApplicationShouldTerminateAfterLastWindowClosed: true,
		},
	})

	// Match CommonUI's frameless client chrome so the main window shares the
	// same 24px titlebar, window buttons, and rounded frame as the C++ app.
	window := app.Window.NewWithOptions(application.WebviewWindowOptions{
		Title:                      devWindowTitle("Style Debugger"),
		Width:                      session.Width,
		Height:                     session.Height,
		MinWidth:                   960,
		MinHeight:                  600,
		Frameless:                  true,
		BackgroundType:             application.BackgroundTypeTransparent,
		BackgroundColour:           application.NewRGBA(0, 0, 0, 0),
		DevToolsEnabled:            false,
		DefaultContextMenuDisabled: true,
		Linux: application.LinuxWindow{
			Icon:                appIcon,
			WindowIsTranslucent: true,
			WebviewGpuPolicy:    application.WebviewGpuPolicyNever,
		},
		URL: "/",
	})

	window.OnWindowEvent(events.Common.WindowRuntimeReady, func(*application.WindowEvent) {
		trimPlatformMemory()
	})

	window.OnWindowEvent(events.Common.WindowLostFocus, func(*application.WindowEvent) {
		trimPlatformMemory()
	})

	window.OnWindowEvent(events.Common.WindowClosing, func(*application.WindowEvent) {
		latest, err := settings.Get()
		if err != nil {
			latest = session
		}
		latest.Width, latest.Height = window.Size()
		if err := settings.Save(latest); err != nil {
			log.Printf("settings: %v", err)
		}
	})

	if err := app.Run(); err != nil {
		log.Fatal(err)
	}
}
