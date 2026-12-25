package main

import (
	"math"
	"path/filepath"
	"testing"
)

// relativeLuminance computes WCAG 2.1 relative luminance for an sRGB color.
func relativeLuminance(c ColorValue) float64 {
	channel := func(b int) float64 {
		v := float64(b) / 255.0
		if v <= 0.03928 {
			return v / 12.92
		}
		return math.Pow((v+0.055)/1.055, 2.4)
	}
	return 0.2126*channel(c.R) + 0.7152*channel(c.G) + 0.0722*channel(c.B)
}

func TestDesignSystemUXInvariants(t *testing.T) {
	root := moduleRoot(t)
	v, err := NewValidator(filepath.Join(root, "..", "schemas"))
	if err != nil {
		t.Fatal(err)
	}
	resolved := resolveRepositoryTokens(t)
	contracts, err := v.loadContracts(filepath.Join(root, "contracts"), resolved)
	if err != nil {
		t.Fatal(err)
	}

	// 1. Tab hover must never reuse the selection fill (prevents hovered inactive
	// tabs from looking brighter/more active than the selected tab).
	tabs := contracts["tabs"]
	if tabs.Colors["pane-hover-bg"] == "semantic.color.surface.selection" {
		t.Fatal("tabs pane-hover-bg must not equal semantic.color.surface.selection")
	}

	// 2. List/table hover must remain neutral lift, distinct from selection.
	for _, name := range []string{"list-row", "table"} {
		c := contracts[name]
		if c.Colors["row-hover"] == "semantic.color.surface.selection" ||
			c.Colors["hover"] == "semantic.color.surface.selection" {
			t.Fatalf("%s hover must differ from selection", name)
		}
		if c.Colors["row-hover"] == "semantic.color.surface.row-hover" ||
			c.Colors["hover"] == "semantic.color.surface.row-hover" {
			t.Fatalf("%s hover should use semantic.color.surface.row-hover-neutral (not teal)", name)
		}
	}

	// 3. score.exceptional must stay harmonious (not hyper-saturated neon #00a6ff).
	exc, err := extractColor(resolved.Tokens["semantic.color.score.exceptional"].Value)
	if err != nil {
		t.Fatal(err)
	}
	if exc.Hex == "#00a6ff" {
		t.Fatal("score.exceptional reverted to neon #00a6ff; keep muted Kanagawa Azure")
	}

	// 4. Card/subtle borders must stay quieter than resting control borders.
	subtle, err := extractColor(resolved.Tokens["semantic.color.border.subtle"].Value)
	if err != nil {
		t.Fatal(err)
	}
	normal, err := extractColor(resolved.Tokens["semantic.color.border.default"].Value)
	if err != nil {
		t.Fatal(err)
	}
	if relativeLuminance(subtle) >= relativeLuminance(normal) {
		t.Fatalf("border.subtle (%s) must be dimmer than border.default (%s)", subtle.Hex, normal.Hex)
	}

	// 5. score.mid must not reuse accent.danger (keeps 6.0-7.4 ratings out of error red).
	scoreMid, err := extractColor(resolved.Tokens["semantic.color.score.mid"].Value)
	if err != nil {
		t.Fatal(err)
	}
	danger, err := extractColor(resolved.Tokens["semantic.color.accent.danger"].Value)
	if err != nil {
		t.Fatal(err)
	}
	if scoreMid.Hex == danger.Hex {
		t.Fatal("score.mid must not match accent.danger; 6.0-7.4 ratings are not errors")
	}
}
