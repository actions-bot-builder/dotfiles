package main

import (
	"encoding/json"
	"os"
	"path/filepath"
	"strings"
	"testing"
)

func TestVSCodeThemeIsDeterministic(t *testing.T) {
	resolved := resolveRepositoryTokens(t)
	first, err := RenderVSCodeTheme(resolved)
	if err != nil {
		t.Fatal(err)
	}
	second, err := RenderVSCodeTheme(resolved)
	if err != nil {
		t.Fatal(err)
	}
	if first != second {
		t.Fatal("RenderVSCodeTheme output is not deterministic")
	}
}

func TestVSCodeThemeMapsSemanticTokens(t *testing.T) {
	resolved := resolveRepositoryTokens(t)
	content, err := RenderVSCodeTheme(resolved)
	if err != nil {
		t.Fatal(err)
	}

	var parsed vscodeColorTheme
	if err := json.Unmarshal([]byte(content), &parsed); err != nil {
		t.Fatalf("invalid VS Code theme JSON: %v", err)
	}
	if parsed.Schema != vscodeThemeSchemaID || parsed.Name != vscodeThemeName || parsed.Type != "dark" {
		t.Fatalf("unexpected VS Code theme metadata: %+v", parsed)
	}
	if parsed.SemanticHighlighting {
		t.Fatal("expected semanticHighlighting to be false")
	}
	for key, want := range map[string]string{
		"activityBar.background":          "#12151c",
		"sideBar.background":              "#181d26",
		"sideBarSectionHeader.background": "#2c3c59",
		"editor.background":               "#161a22",
		"editor.foreground":               "#e4dfc8",
		"tab.activeBackground":            "#20252e",
		"breadcrumb.background":           "#20252e",
		"tab.inactiveBackground":          "#161a22",
		"terminal.background":             "#161a22",
		"panel.background":                "#12151c",
		"list.activeSelectionBackground":  "#2a3444",
		"focusBorder":                     "#94b4ea",
		"scrollbarSlider.background":      "#3f4d6880",
		"quickInputList.focusBackground":  "#3e5481",
	} {
		if got := parsed.Colors[key]; got != want {
			t.Errorf("colors[%q] = %q, want %q", key, got, want)
		}
	}
	if len(parsed.TokenColors) == 0 {
		t.Fatal("expected non-empty tokenColors")
	}
}

func TestVSCodePackageJSONIsValid(t *testing.T) {
	content, err := RenderVSCodePackageJSON()
	if err != nil {
		t.Fatal(err)
	}

	var pkg struct {
		Name        string   `json:"name"`
		DisplayName string   `json:"displayName"`
		Categories  []string `json:"categories"`
		Contributes struct {
			Themes []struct {
				Label   string `json:"label"`
				UITheme string `json:"uiTheme"`
				Path    string `json:"path"`
			} `json:"themes"`
		} `json:"contributes"`
	}
	if err := json.Unmarshal([]byte(content), &pkg); err != nil {
		t.Fatalf("invalid package.json: %v", err)
	}
	if pkg.Name != vscodeThemeExtensionName || pkg.DisplayName != vscodeThemeName {
		t.Fatalf("unexpected VS Code theme package metadata: %+v", pkg)
	}
	if len(pkg.Categories) != 1 || pkg.Categories[0] != "Themes" {
		t.Fatalf("unexpected categories: %v", pkg.Categories)
	}
	if len(pkg.Contributes.Themes) != 1 {
		t.Fatalf("expected 1 contributed theme, got %d", len(pkg.Contributes.Themes))
	}
	theme := pkg.Contributes.Themes[0]
	if theme.Label != vscodeThemeName || theme.UITheme != "vs-dark" || theme.Path != "./themes/"+vscodeThemeFileName {
		t.Fatalf("unexpected contributed theme entry: %+v", theme)
	}
}

func TestVSCodeThemeReflectsTokenChangesAndRejectsMissingTokens(t *testing.T) {
	if _, err := RenderVSCodeTheme(nil); err == nil {
		t.Fatal("expected an error for a nil resolved document")
	}

	resolved := resolveRepositoryTokens(t)
	orig := resolved.Tokens["semantic.color.surface.sidebar"]
	resolved.Tokens["semantic.color.surface.sidebar"] = &ResolvedToken{
		Path: "semantic.color.surface.sidebar",
		Type: "color",
		Value: map[string]any{
			"colorSpace": "srgb",
			"components": []any{0.0, 0.0, 0.0},
			"hex":        "#010203",
		},
	}
	updated, err := RenderVSCodeTheme(resolved)
	if err != nil {
		t.Fatalf("RenderVSCodeTheme failed after token override: %v", err)
	}
	if !strings.Contains(updated, `"sideBar.background": "#010203"`) {
		t.Fatal("expected overridden color #010203 in generated VS Code theme")
	}
	resolved.Tokens["semantic.color.surface.sidebar"] = orig

	delete(resolved.Tokens, "semantic.color.surface.sidebar")
	if _, err := RenderVSCodeTheme(resolved); err == nil {
		t.Fatal("expected an error for a missing VS Code theme color token")
	}
}

func TestRunValidatesAndChecksVSCodeTheme(t *testing.T) {
	root := moduleRoot(t)
	tmp := t.TempDir()

	vscodeDir := filepath.Join(tmp, "vscode")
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
		ZedOut:             filepath.Join(tmp, "zed", "themes", "theme.json"),
		VSCodeOutDir:       vscodeDir,
		BundleOut:          filepath.Join(tmp, "bundle.json"),
	}

	checkCfg := cfg
	checkCfg.CheckOnly = true
	if err := run(checkCfg); err == nil {
		t.Fatal("expected --check to fail before VS Code theme outputs exist")
	}

	if err := run(cfg); err != nil {
		t.Fatalf("run write failed: %v", err)
	}
	if err := run(checkCfg); err != nil {
		t.Fatalf("run --check failed on fresh outputs: %v", err)
	}

	themePath := filepath.Join(vscodeDir, "themes", vscodeThemeFileName)
	for _, expected := range []string{
		filepath.Join(vscodeDir, "package.json"),
		themePath,
	} {
		if _, err := os.Stat(expected); err != nil {
			t.Fatalf("expected generated file %s: %v", expected, err)
		}
	}

	if err := os.WriteFile(themePath, []byte("{\"stale\":true}\n"), 0o644); err != nil {
		t.Fatal(err)
	}
	if err := run(checkCfg); err == nil {
		t.Fatal("expected --check to fail when generated VS Code theme is stale")
	}
}
