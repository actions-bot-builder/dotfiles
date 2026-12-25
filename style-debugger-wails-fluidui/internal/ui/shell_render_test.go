//go:build cgo

package ui

import (
	"hash/fnv"
	"testing"

	"github.com/actions-bot-builder/dotfiles/style-debugger-wails-fluidui/internal/services"
	"github.com/actions-bot-builder/dotfiles/style-debugger-wails-fluidui/internal/theme"
	"github.com/wailsapp/wails/v3/pkg/fluidui"
)

func TestShellRendersEveryPageOffscreen(t *testing.T) {
	state := NewAppState(services.NewGalleryService(), nil, services.DefaultSession())
	shell := NewShell(state, HostActions{})
	appUI := fluidui.NewUI()
	if err := appUI.AddTree(shell.Build()); err != nil {
		t.Fatalf("AddTree failed: %v", err)
	}

	const width, height = 960, 600
	palette := theme.ToFluidUITheme(theme.DefaultConfig(), true)
	renderer, err := fluidui.NewRenderer(width, height, 1, palette)
	if err != nil {
		t.Fatalf("NewRenderer failed: %v", err)
	}
	defer renderer.Close()

	seenPages := make(map[uint64]string)
	for _, page := range []struct{ tab, id string }{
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
		viewport := fluidui.Rect{W: width, H: height}
		if err := appUI.Layout(viewport); err != nil {
			t.Fatalf("Layout(%s) failed: %v", page.tab, err)
		}
		renderer.Clear()
		appUI.DrawViewport(renderer, viewport)
		image := renderer.Image()
		if image.Bounds().Dx() != width || image.Bounds().Dy() != height {
			t.Fatalf("%s render bounds = %v, want %dx%d", page.tab, image.Bounds(), width, height)
		}

		pageBounds, ok := appUI.Bounds(page.id)
		if !ok {
			t.Fatalf("%s page has no laid-out bounds", page.tab)
		}
		left, top := int(pageBounds.X), int(pageBounds.Y)
		right, bottom := int(pageBounds.X+pageBounds.W), int(pageBounds.Y+pageBounds.H)
		if left < 0 {
			left = 0
		}
		if top < 0 {
			top = 0
		}
		if right > width {
			right = width
		}
		if bottom > height {
			bottom = height
		}
		if right <= left || bottom <= top {
			t.Fatalf("%s page has empty visible bounds: %+v", page.tab, pageBounds)
		}
		background := palette.Background
		backgroundR, backgroundG, backgroundB, backgroundA := background.RGBA()
		pageHash := fnv.New64a()
		row := make([]byte, (right-left)*4)
		paintedPagePixels := 0
		for y := top; y < bottom; y++ {
			for x := left; x < right; x++ {
				r, g, b, a := image.At(x, y).RGBA()
				if r != backgroundR || g != backgroundG || b != backgroundB || a != backgroundA {
					paintedPagePixels++
				}
				offset := (x - left) * 4
				row[offset] = byte(r >> 8)
				row[offset+1] = byte(g >> 8)
				row[offset+2] = byte(b >> 8)
				row[offset+3] = byte(a >> 8)
			}
			if _, err := pageHash.Write(row); err != nil {
				t.Fatalf("%s page hash failed: %v", page.tab, err)
			}
		}
		if paintedPagePixels < 1000 {
			t.Fatalf("%s offscreen page rendered only %d non-background pixels", page.tab, paintedPagePixels)
		}
		if previous, duplicate := seenPages[pageHash.Sum64()]; duplicate {
			t.Fatalf("%s page rendered identically to %s", page.tab, previous)
		}
		seenPages[pageHash.Sum64()] = page.tab
	}
}
