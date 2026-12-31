package main

import (
	"encoding/json"
	"os"
	"path/filepath"
	"strings"
	"testing"
)

func TestWincThemeResolvesTokensAndMatchesV040Format(t *testing.T) {
	resolved := resolveRepositoryTokens(t)

	first, err := RenderWincTheme(resolved)
	if err != nil {
		t.Fatalf("RenderWincTheme failed: %v", err)
	}
	second, err := RenderWincTheme(resolved)
	if err != nil {
		t.Fatalf("RenderWincTheme failed on second pass: %v", err)
	}
	if first != second {
		t.Fatal("RenderWincTheme output is not deterministic")
	}

	if err := ValidateWincThemeBytes("commonui-kanagawa-wave.json", []byte(first)); err != nil {
		t.Fatalf("ValidateWincThemeBytes failed: %v", err)
	}

	var parsed map[string]any
	if err := json.Unmarshal([]byte(first), &parsed); err != nil {
		t.Fatalf("invalid JSON from RenderWincTheme: %v", err)
	}
	if got := parsed["name"]; got != wincThemeName {
		t.Fatalf("expected name %q, got %v", wincThemeName, got)
	}
	if got := parsed["base"]; got != wincThemeBase {
		t.Fatalf("expected base %q, got %v", wincThemeBase, got)
	}
	for _, key := range []string{"dark", "tintedTab", "tintedRows"} {
		if got := parsed[key]; got != true {
			t.Errorf("expected %s=true, got %v", key, got)
		}
	}

	colors := parsed["colors"].(map[string]any)
	for key, want := range map[string]string{
		"frame":      "#1c212b",
		"card":       "#161a22",
		"popup":      "#1c2026",
		"text":       "#e4dfc8",
		"textMuted":  "#c4c5b0",
		"textDim":    "#8a897d",
		"accent":     "#94b4ea",
		"accentFill": "#3e5481",
		"selection":  "#3e5481",
		"error":      "#e08086",
		"warning":    "#f0d8a0",
	} {
		if got := colors[key]; got != want {
			t.Errorf("colors.%s = %v, want %s", key, got, want)
		}
	}

	groupChecks := []struct {
		group string
		key   string
		want  string
	}{
		{"gutter", "normal", "#8a897d"},
		{"gutter", "current", "#e4dfc8"},
		{"git", "modified", "#94b4ea"},
		{"git", "added", "#9cc488"},
		{"git", "deleted", "#e08086"},
		{"git", "conflict", "#b4a8e0"},
		{"git", "untracked", "#e0a4b8"},
		{"diff", "modified", "#94b4ea"},
		{"diff", "added", "#9cc488"},
		{"diff", "deleted", "#e08086"},
		{"syntax", "text", "#e4dfc8"},
		{"syntax", "keyword", "#f0d8a0"},
		{"syntax", "type", "#9cc488"},
		{"syntax", "string", "#e08086"},
		{"syntax", "number", "#f8b888"},
		{"syntax", "comment", "#8a897d"},
		{"syntax", "function", "#f8b888"},
		{"syntax", "decorator", "#f0d8a0"},
		{"syntax", "property", "#b8d4f0"},
		{"syntax", "interpolation", "#a8d4e0"},
		{"syntax", "variable", "#b8d4f0"},
		{"syntax", "parameter", "#b4a8e0"},
		{"syntax", "constant", "#f8b888"},
		{"syntax", "namespace", "#9cc488"},
		{"syntax", "builtin", "#9cc488"},
		{"syntax", "operator", "#e4dfc8"},
		{"syntax", "tag", "#94c0b4"},
		{"syntax", "attribute", "#94c0b4"},
		{"syntax", "escape", "#a8d4e0"},
		{"syntax", "macro", "#f0d8a0"},
		{"ansi", "black", "#12151c"},
		{"ansi", "red", "#e08086"},
		{"ansi", "green", "#9cc488"},
		{"ansi", "yellow", "#f0d8a0"},
		{"ansi", "blue", "#94b4ea"},
		{"ansi", "magenta", "#b4a8e0"},
		{"ansi", "cyan", "#94c0b4"},
		{"ansi", "white", "#c4c5b0"},
		{"ansi", "brightBlack", "#8a897d"},
		{"ansi", "brightRed", "#f0a0a4"},
		{"ansi", "brightGreen", "#b4e09c"},
		{"ansi", "brightYellow", "#fae8b8"},
		{"ansi", "brightBlue", "#b8d4f0"},
		{"ansi", "brightMagenta", "#e0a4b8"},
		{"ansi", "brightCyan", "#a8d4e0"},
		{"ansi", "brightWhite", "#e4dfc8"},
		{"find", "match", "#f0d8a02e"},
		{"find", "current", "#f8b88880"},
		{"find", "ruler", "#f0d8a0e0"},
		{"terminal", "foreground", "#e4dfc8"},
		{"terminal", "background", "#161a22"},
		{"terminal", "cursor", "#94b4ea"},
		{"terminal", "cursorText", "#161a22"},
		{"terminal", "selection", "#3e5481"},
		{"editor", "caret", "#94b4ea"},
		{"editor", "currentLine", "#1e2430"},
		{"editor", "selectionInactive", "#3a4f7a"},
		{"editor", "occurrence", "#2c3c59"},
		{"editor", "matchBrace", "#2c3c59"},
		{"editor", "indentGuide", "#283142"},
		{"editor", "indentGuideActive", "#94b4ea"},
	}
	for _, check := range groupChecks {
		group := colors[check.group].(map[string]any)
		if got := group[check.key]; got != check.want {
			t.Errorf("colors.%s.%s = %v, want %s", check.group, check.key, got, check.want)
		}
	}

	syntax := colors["syntax"].(map[string]any)
	if len(syntax) != len(wincColorGroups["syntax"]) {
		t.Errorf("syntax has %d keys, want %d", len(syntax), len(wincColorGroups["syntax"]))
	}
	ansi := colors["ansi"].(map[string]any)
	if len(ansi) != len(wincColorGroups["ansi"]) {
		t.Errorf("ansi has %d keys, want %d", len(ansi), len(wincColorGroups["ansi"]))
	}
}

func TestWincThemeReflectsTokenChangesAndRejectsMissingToken(t *testing.T) {
	resolved := resolveRepositoryTokens(t)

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
	updated, err := RenderWincTheme(resolved)
	if err != nil {
		t.Fatalf("RenderWincTheme failed after token override: %v", err)
	}
	if !strings.Contains(updated, `"frame": "#010203"`) {
		t.Fatal("expected updated token color #010203 in generated Winc theme")
	}
	if err := ValidateWincThemeBytes("updated.json", []byte(updated)); err != nil {
		t.Fatalf("updated theme failed validation: %v", err)
	}
	resolved.Tokens["semantic.color.surface.window"] = orig

	delete(resolved.Tokens, "semantic.color.surface.window")
	if _, err := RenderWincTheme(resolved); err == nil {
		t.Fatal("expected missing semantic color token to return an error")
	}
}

func TestWincThemeValidatorRejectsInvalidThemes(t *testing.T) {
	valid := `{"name":"Test","base":"winc-night","dark":true,"tintedTab":true,"tintedRows":true,"colors":{"frame":"#123456","syntax":{"keyword":"#abc"}}}`
	if err := ValidateWincThemeBytes("valid.json", []byte(valid)); err != nil {
		t.Fatalf("valid theme rejected: %v", err)
	}

	cases := []struct {
		name    string
		payload string
	}{
		{"invalid json", `{"name":`},
		{"not an object", `[]`},
		{"unknown top-level key", `{"name":"Test","variant":"dark"}`},
		{"unknown dev-only group key", `{"colors":{"syntax":{"variant":"#fff"}}}`},
		{"unknown editor key", `{"colors":{"editor":{"occurrenceWrite":"#fff"}}}`},
		{"invalid color", `{"colors":{"accent":"rgba(0,0,0,1)"}}`},
		{"invalid nested color", `{"colors":{"syntax":{"keyword":"#12"}}}`},
		{"nested group not object", `{"colors":{"ansi":"#fff"}}`},
		{"non-boolean flag", `{"dark":"true"}`},
		{"non-string name", `{"name":42}`},
	}
	for _, tc := range cases {
		if err := ValidateWincThemeBytes(tc.name+".json", []byte(tc.payload)); err == nil {
			t.Errorf("%s: expected validation error", tc.name)
		}
	}
}

func TestRunValidatesAndChecksWincTheme(t *testing.T) {
	root := moduleRoot(t)
	tmp := t.TempDir()

	wincPath := filepath.Join(tmp, "winc", "themes", "commonui-kanagawa-wave.json")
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
		WincOut:            wincPath,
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

	if err := os.WriteFile(wincPath, []byte(`{"stale":true}\n`), 0o644); err != nil {
		t.Fatal(err)
	}
	if err := run(checkCfg); err == nil {
		t.Fatal("expected --check to fail when generated Winc theme is stale")
	}
}
