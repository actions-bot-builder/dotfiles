package theme

import (
	"testing"

	"github.com/actions-bot-builder/dotfiles/style-debugger-wails-fluidui/internal/tokens"
)

func TestDiffConfigsAndToFluidUITheme(t *testing.T) {
	base := DefaultConfig()
	next := base.Clone()
	next.Colors["accent"] = "#ff5500"
	next.BaseFontPx = 15
	next.TableRowHeightPx = 32

	changes := DiffConfigs(base, next)
	if len(changes) != 3 {
		t.Fatalf("expected 3 changes, got %d: %+v", len(changes), changes)
	}
	if changes[0].Label != "Accent" || changes[1].Label != "Base font size" || changes[2].Label != "Table row height" {
		t.Fatalf("unexpected change labels: %+v", changes)
	}

	darkTheme := ToFluidUITheme(base, true)
	if !darkTheme.Dark {
		t.Fatal("expected dark theme")
	}
	if darkTheme.Background != tokens.ColorSurfaceWindow {
		t.Fatalf("unexpected background: %v", darkTheme.Background)
	}
	if darkTheme.Primary != tokens.ColorAccentPrimary {
		t.Fatalf("unexpected primary: %v", darkTheme.Primary)
	}

	overridden := ToFluidUITheme(next, true)
	if got := ToHex(overridden.Primary); got != "#ff5500" {
		t.Fatalf("override primary = %s, want #ff5500", got)
	}
}
