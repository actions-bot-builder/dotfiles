package main

import (
	"path/filepath"
	"strings"
	"testing"
)

func resolveRepositoryTokens(t *testing.T) *ResolvedDocument {
	t.Helper()
	root := moduleRoot(t)
	v, err := NewValidator(filepath.Join(root, "..", "schemas"))
	if err != nil {
		t.Fatalf("NewValidator failed: %v", err)
	}
	resolved, err := ResolveFromFile(filepath.Join(root, "kanagawa-wave.resolver.json"), nil, v)
	if err != nil {
		t.Fatalf("ResolveFromFile failed: %v", err)
	}
	return resolved
}

// The stylesheet is the only place a web consumer reads a colour, so an alias
// that resolved to the wrong primitive, or an alpha that was dropped, is a
// visual regression in every component at once.
func TestWebCSSResolvesAliasesAndPreservesAlpha(t *testing.T) {
	css, err := RenderWebCSS(resolveRepositoryTokens(t))
	if err != nil {
		t.Fatalf("RenderWebCSS failed: %v", err)
	}

	for _, want := range []string{
		"--semantic-color-surface-window: #1c212b;",
		"--semantic-color-surface-row-hover: rgba(37, 74, 94, 0.549);",
		"--component-button-height-compact: 24px;",
		"--primitive-motion-duration-hover: 120ms;",
		"--primitive-motion-easing-out-cubic: cubic-bezier(0.33, 1, 0.68, 1);",
		`--primitive-font-family-sans: "Atkinson Hyperlegible Next", "Atkinson Hyperlegible", "Noto Sans", "Sans Serif";`,
		"--semantic-typography-body-font-size: 13px;",
		"--semantic-typography-body-line-height: 1.25;",
		"--semantic-typography-mono-font-family: \"JetBrainsMono Nerd Font\", \"JetBrainsMono Nerd Font Mono\", \"monospace\";",
	} {
		if !strings.Contains(css, want) {
			t.Errorf("stylesheet is missing %q", want)
		}
	}

	if strings.Contains(css, "--component-button-relief-depth") {
		t.Error("button relief depth must not be generated: buttons are flat fills")
	}
	if strings.Contains(css, "var(--") {
		t.Error("stylesheet must carry resolved values, not var() chains")
	}
	if strings.Contains(css, "{primitive.") || strings.Contains(css, "{semantic.") {
		t.Error("stylesheet still contains an unresolved DTCG reference")
	}
}

func TestWebTSAndDTSAreDeterministic(t *testing.T) {
	resolved := resolveRepositoryTokens(t)

	first, err := RenderWebTS(resolved)
	if err != nil {
		t.Fatalf("RenderWebTS failed: %v", err)
	}
	second, err := RenderWebTS(resolved)
	if err != nil {
		t.Fatalf("RenderWebTS failed on the second pass: %v", err)
	}
	if first != second {
		t.Fatal("RenderWebTS is not deterministic")
	}

	for _, want := range []string{
		`"semantic.geometry.control-height-px": 24,`,
		`"semantic.color.surface.row-hover": "rgba(37, 74, 94, 0.549)",`,
		`"primitive.motion.duration.hover": 120,`,
		`"primitive.motion.easing.out-cubic": [0.33, 1, 0.68, 1],`,
		"export type TokenName = keyof typeof tokens;",
		"export function cssVar(name: TokenName): string {",
	} {
		if !strings.Contains(first, want) {
			t.Errorf("TypeScript module is missing %q", want)
		}
	}

	dts := RenderWebDTS(resolved)
	if dts != RenderWebDTS(resolved) {
		t.Fatal("RenderWebDTS is not deterministic")
	}
	for _, want := range []string{
		`"--semantic-color-surface-window"`,
		`"--component-button-height-compact"`,
		`"--semantic-typography-body-font-size"`,
	} {
		if !strings.Contains(dts, want) {
			t.Errorf("declaration file is missing %q", want)
		}
	}
	if strings.Contains(dts, `" |`) {
		t.Error("declaration union must not emit trailing pipe characters")
	}
	if strings.Contains(dts, `" |`) {
		t.Error("declaration union must not emit trailing pipe characters")
	}
	if !strings.HasSuffix(strings.TrimSpace(dts), ";") {
		t.Error("declaration union must end with a semicolon")
	}
}

// A new DTCG type must fail generation loudly instead of emitting an empty
// declaration that a browser silently ignores.
func TestWebCSSRejectsUnsupportedTokenType(t *testing.T) {
	resolved := &ResolvedDocument{Tokens: map[string]*ResolvedToken{
		"semantic.color.broken": {Path: "semantic.color.broken", Type: "strokeStyle", Value: "dashed"},
	}}
	if _, err := RenderWebCSS(resolved); err == nil {
		t.Fatal("expected an error for an unsupported token type")
	}
	if _, err := RenderWebTS(resolved); err == nil {
		t.Fatal("expected an error for an unsupported token type")
	}
}
