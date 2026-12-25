package main

import (
	"encoding/json"
	"strings"
	"testing"
)

func TestFluidUIThemeJSONIsDeterministicAndValid(t *testing.T) {
	resolved := resolveRepositoryTokens(t)

	first, err := RenderFluidUIThemeJSON(resolved)
	if err != nil {
		t.Fatalf("RenderFluidUIThemeJSON failed: %v", err)
	}
	second, err := RenderFluidUIThemeJSON(resolved)
	if err != nil {
		t.Fatalf("RenderFluidUIThemeJSON second pass failed: %v", err)
	}
	if first != second {
		t.Fatal("RenderFluidUIThemeJSON output is not deterministic")
	}

	var parsed fluidUIThemeDoc
	if err := json.Unmarshal([]byte(first), &parsed); err != nil {
		t.Fatalf("invalid FluidUI theme JSON: %v", err)
	}
	if parsed.Extends != "borealis" {
		t.Fatalf("expected extends=borealis, got %q", parsed.Extends)
	}
	if parsed.Tokens["primary"] != "#94b4ea" {
		t.Fatalf("expected primary=#94b4ea, got %q", parsed.Tokens["primary"])
	}
	if parsed.Tokens["ring"] != "{primary}" {
		t.Fatalf("expected ring={primary}, got %q", parsed.Tokens["ring"])
	}
	if parsed.Tokens["radius"] != "5px" {
		t.Fatalf("expected radius=5px, got %q", parsed.Tokens["radius"])
	}
	if parsed.Dark["primary"] != "#94b4ea" {
		t.Fatalf("expected dark.primary=#94b4ea, got %q", parsed.Dark["primary"])
	}
	for _, name := range []string{
		"background",
		"foreground",
		"card",
		"cardForeground",
		"popover",
		"popoverForeground",
		"primaryForeground",
		"secondary",
		"muted",
		"accent",
		"destructive",
		"destructiveForeground",
		"border",
		"input",
		"chart1",
		"chart5",
		"sidebar",
		"sidebarPrimary",
		"sidebarBorder",
		"sidebarRing",
	} {
		if parsed.Dark[name] == "" {
			t.Errorf("expected generated dark theme token %q", name)
		}
	}
	if parsed.Metrics["buttonHeight"] != float64(24) {
		t.Fatalf("expected metrics.buttonHeight=24, got %v", parsed.Metrics["buttonHeight"])
	}
	for name, want := range map[string]float64{
		"controlHeight":  24,
		"textSize":       13,
		"checkboxSize":   16,
		"radioSize":      18,
		"progressHeight": 22,
		"controlRadius":  5,
	} {
		if got := parsed.Metrics[name]; got != want {
			t.Errorf("metrics.%s = %v, want %v", name, got, want)
		}
	}
}

func TestFluidUIGoIsDeterministicAndComplete(t *testing.T) {
	resolved := resolveRepositoryTokens(t)

	first, err := RenderFluidUIGo(resolved)
	if err != nil {
		t.Fatalf("RenderFluidUIGo failed: %v", err)
	}
	second, err := RenderFluidUIGo(resolved)
	if err != nil {
		t.Fatalf("RenderFluidUIGo second pass failed: %v", err)
	}
	if first != second {
		t.Fatal("RenderFluidUIGo output is not deterministic")
	}

	normalised := strings.Join(strings.Fields(first), " ")
	for _, needle := range []string{
		"package tokens",
		`const ColorSurfaceWindowHex = "#1c212b"`,
		"var ColorSurfaceWindow = color.NRGBA{R: 28, G: 33, B: 43, A: 255}",
		"var ColorSurfaceRowHover = color.NRGBA{R: 37, G: 74, B: 94, A: 140}",
		"Space8 float64 = 8.0",
		"RadiusBase float64 = 5.0",
		"GeometryBaseFontPx float64 = 13.0",
		"MotionDurationHoverMs int = 120",
		"const MeterHeight float64 = 8.0",
		"const BadgeScoreThresholdMid float64 = 7.5",
		"const TableHeaderHeight float64 = 28.0",
		"const DialControlSize float64 = 50.0",
		"const LcdHeight float64 = 30.0",
	} {
		if !strings.Contains(normalised, needle) {
			t.Errorf("FluidUI Go token output missing %q", needle)
		}
	}
}

func TestFluidUIGeneratorsRejectNilAndMissingTokens(t *testing.T) {
	if _, err := RenderFluidUIThemeJSON(nil); err == nil {
		t.Fatal("expected error for nil resolved document in RenderFluidUIThemeJSON")
	}
	if _, err := RenderFluidUIGo(nil); err == nil {
		t.Fatal("expected error for nil resolved document in RenderFluidUIGo")
	}

	resolved := resolveRepositoryTokens(t)
	delete(resolved.Tokens, "semantic.color.accent.primary")
	if _, err := RenderFluidUIThemeJSON(resolved); err == nil {
		t.Fatal("expected error for missing accent.primary token")
	}
}
