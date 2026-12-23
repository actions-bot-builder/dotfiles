package main

import (
	"encoding/json"
	"os"
	"path/filepath"
	"strings"
	"testing"
)

func TestZedThemeResolvesTokensAndMatchesSchema(t *testing.T) {
	root := moduleRoot(t)
	v, err := NewValidator(filepath.Join(root, "..", "schemas"))
	if err != nil {
		t.Fatalf("NewValidator failed: %v", err)
	}
	resolved := resolveRepositoryTokens(t)

	first, err := RenderZedTheme(resolved)
	if err != nil {
		t.Fatalf("RenderZedTheme failed: %v", err)
	}
	second, err := RenderZedTheme(resolved)
	if err != nil {
		t.Fatalf("RenderZedTheme failed on second pass: %v", err)
	}
	if first != second {
		t.Fatal("RenderZedTheme output is not deterministic")
	}

	if err := v.ValidateZedThemeBytes("commonui-kanagawa-wave.json", []byte(first)); err != nil {
		t.Fatalf("ValidateZedThemeBytes failed: %v", err)
	}

	var parsed map[string]any
	if err := json.Unmarshal([]byte(first), &parsed); err != nil {
		t.Fatalf("invalid JSON from RenderZedTheme: %v", err)
	}
	if got := parsed["$schema"]; got != zedThemeSchemaID {
		t.Fatalf("expected $schema %q, got %v", zedThemeSchemaID, got)
	}
	themes := parsed["themes"].([]any)
	theme := themes[0].(map[string]any)
	if got := theme["name"]; got != "CommonUI Kanagawa Wave" {
		t.Fatalf("expected theme name CommonUI Kanagawa Wave, got %v", got)
	}
	style := theme["style"].(map[string]any)
	if style["background"] != "#1c212b" {
		t.Fatalf("unexpected background: %v", style["background"])
	}
	if style["editor.background"] != "#161a22" {
		t.Fatalf("unexpected editor.background: %v", style["editor.background"])
	}
	if style["tab.active_background"] != "#3a4f7a" {
		t.Fatalf("unexpected tab.active_background: %v", style["tab.active_background"])
	}
	if style["tab.inactive_background"] != "#161a22" {
		t.Fatalf("unexpected tab.inactive_background: %v", style["tab.inactive_background"])
	}
	if style["tab_bar.background"] != "#1c212b" {
		t.Fatalf("unexpected tab_bar.background: %v", style["tab_bar.background"])
	}
	if style["text.accent"] != "#94b4ea" {
		t.Fatalf("unexpected text.accent: %v", style["text.accent"])
	}
	if style["terminal.ansi.dim_black"] != "#12151c99" {
		t.Fatalf("unexpected terminal.ansi.dim_black: %v", style["terminal.ansi.dim_black"])
	}
	if style["element.selection_background"] != "#5a6d94" {
		t.Fatalf("unexpected element.selection_background: %v", style["element.selection_background"])
	}
	players := style["players"].([]any)
	if players[0].(map[string]any)["selection"] != "#5a6d94" {
		t.Fatalf("unexpected player[0].selection: %v", players[0])
	}
	if players[1].(map[string]any)["selection"] != "#9cc48840" {
		t.Fatalf("unexpected player[1].selection: %v", players[1])
	}
	syntax := style["syntax"].(map[string]any)
	for _, scope := range []string{"string", "string.special"} {
		highlight := syntax[scope].(map[string]any)
		if highlight["color"] != "#e08086" {
			t.Errorf("unexpected %s highlight color: %v", scope, highlight["color"])
		}
	}
	comment := syntax["comment"].(map[string]any)
	if comment["color"] != "#8a897d" || comment["font_style"] != "italic" {
		t.Fatalf("unexpected comment highlight style: %v", comment)
	}
}

func TestZedThemeReflectsTokenChangesAndRejectsMissingToken(t *testing.T) {
	root := moduleRoot(t)
	v, err := NewValidator(filepath.Join(root, "..", "schemas"))
	if err != nil {
		t.Fatal(err)
	}
	resolved := resolveRepositoryTokens(t)

	// Mutate a token in the resolved map and confirm the generated theme
	// uses the updated value rather than hardcoded constants.
	orig := resolved.Tokens["semantic.color.surface.window"]
	resolved.Tokens["semantic.color.surface.window"] = &ResolvedToken{
		Path: "semantic.color.surface.window",
		Type: "color",
		Value: map[string]any{
			"colorSpace": "srgb",
			"components": []any{0.0, 0.0, 0.0},
			"hex":        "#010203",
		},
	}
	updated, err := RenderZedTheme(resolved)
	if err != nil {
		t.Fatalf("RenderZedTheme failed after token override: %v", err)
	}
	if !strings.Contains(updated, `"background": "#010203"`) {
		t.Fatal("expected updated token color #010203 in generated Zed theme")
	}
	if err := v.ValidateZedThemeBytes("updated.json", []byte(updated)); err != nil {
		t.Fatalf("updated theme failed schema validation: %v", err)
	}
	resolved.Tokens["semantic.color.surface.window"] = orig

	delete(resolved.Tokens, "semantic.color.surface.window")
	if _, err := RenderZedTheme(resolved); err == nil {
		t.Fatal("expected missing semantic color token to return an error")
	}
}

func TestZedThemeSchemaRejectsInvalidThemes(t *testing.T) {
	root := moduleRoot(t)
	v, err := NewValidator(filepath.Join(root, "..", "schemas"))
	if err != nil {
		t.Fatal(err)
	}

	cases := []struct {
		name    string
		payload string
	}{
		{
			name:    "unknown style field",
			payload: `{"name":"Test","author":"Test","themes":[{"name":"T","appearance":"dark","style":{"editor.backgound":"#161a22"}}]}`,
		},
		{
			name:    "non-hex color",
			payload: `{"name":"Test","author":"Test","themes":[{"name":"T","appearance":"dark","style":{"background":"rgba(0,0,0,1)"}}]}`,
		},
		{
			name:    "invalid appearance",
			payload: `{"name":"Test","author":"Test","themes":[{"name":"T","appearance":"midnight","style":{}}]}`,
		},
		{
			name:    "invalid syntax font_weight",
			payload: `{"name":"Test","author":"Test","themes":[{"name":"T","appearance":"dark","style":{"syntax":{"keyword":{"color":"#b4a8e0","font_weight":450}}}}]}`,
		},
		{
			name:    "missing themes",
			payload: `{"name":"Test","author":"Test"}`,
		},
	}
	for _, tc := range cases {
		if err := v.ValidateZedThemeBytes(tc.name+".json", []byte(tc.payload)); err == nil {
			t.Errorf("%s: expected schema validation error", tc.name)
		}
	}
}

func TestRunValidatesAndChecksZedTheme(t *testing.T) {
	root := moduleRoot(t)
	tmp := t.TempDir()

	zPath := filepath.Join(tmp, "zed", "themes", "commonui-kanagawa-wave.json")
	cfg := Config{
		ResolverPath:       filepath.Join(root, "kanagawa-wave.resolver.json"),
		SchemasDir:         filepath.Join(root, "..", "schemas"),
		ContractsDir:       filepath.Join(root, "contracts"),
		TokensDir:          filepath.Join(root, "tokens"),
		ThemeAliasesPath:   filepath.Join(root, "theme-aliases.json"),
		ThemeAliasesCppOut: filepath.Join(tmp, "generated_theme_aliases.h"),
		ThemeAliasesQmlOut: filepath.Join(tmp, "ThemeAliases.js"),
		CppOut:             filepath.Join(tmp, "design_tokens.h"),
		QmlOut:             filepath.Join(tmp, "Tokens.qml"),
		PythonOut:          filepath.Join(tmp, "commonui_tokens.py"),
		RustOut:            filepath.Join(tmp, "tokens.rs"),
		SlintOut:           filepath.Join(tmp, "DesignTokens.slint"),
		WebCSSOut:          filepath.Join(tmp, "tokens.css"),
		WebTSOut:           filepath.Join(tmp, "tokens.ts"),
		WebDTSOut:          filepath.Join(tmp, "tokens.css.d.ts"),
		ZedOut:             zPath,
		BundleOut:          filepath.Join(tmp, "bundle.json"),
	}

	validateCfg := cfg
	validateCfg.ValidateOnly = true
	if err := run(validateCfg); err != nil {
		t.Fatalf("run --validate-only failed: %v", err)
	}

	if err := run(cfg); err != nil {
		t.Fatalf("run write failed: %v", err)
	}

	checkCfg := cfg
	checkCfg.CheckOnly = true
	if err := run(checkCfg); err != nil {
		t.Fatalf("run --check failed on fresh outputs: %v", err)
	}

	if err := os.WriteFile(zPath, []byte("{\"stale\":true}\n"), 0o644); err != nil {
		t.Fatal(err)
	}
	if err := run(checkCfg); err == nil {
		t.Fatal("expected --check to fail when generated Zed theme is stale")
	}

}
