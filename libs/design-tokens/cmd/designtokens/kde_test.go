package main

import (
	"encoding/json"
	"math"
	"os"
	"path/filepath"
	"strings"
	"testing"
)

func TestKdeOutputsAreDeterministic(t *testing.T) {
	resolved := resolveRepositoryTokens(t)

	renderers := map[string]func(*ResolvedDocument) (string, error){
		"colors":  RenderKdeColorScheme,
		"theme":   RenderPlasmaDesktopThemeColors,
		"konsole": RenderKonsoleColorScheme,
	}
	for name, render := range renderers {
		first, err := render(resolved)
		if err != nil {
			t.Fatalf("%s: render failed: %v", name, err)
		}
		second, err := render(resolved)
		if err != nil {
			t.Fatalf("%s: second render failed: %v", name, err)
		}
		if first != second {
			t.Fatalf("%s: output is not deterministic", name)
		}
		if !strings.Contains(first, kdeGeneratedNotice) {
			t.Fatalf("%s: missing generated-file notice", name)
		}
	}
}

func TestKdeColorSchemeMapsSemanticTokens(t *testing.T) {
	resolved := resolveRepositoryTokens(t)
	scheme, err := RenderKdeColorScheme(resolved)
	if err != nil {
		t.Fatalf("RenderKdeColorScheme failed: %v", err)
	}

	// One RGB triple per surface role in the plan, so a token remapping is caught
	// here rather than at the next visual inspection of a Plasma session.
	for _, expected := range []string{
		"BackgroundNormal=28,33,43",    // surface.window  #1c212b
		"BackgroundAlternate=22,26,34", // surface.default #161a22
		"BackgroundNormal=38,47,62",    // surface.button  #262f3e
		"BackgroundNormal=42,52,68",    // surface.elevated #2a3444
		"BackgroundNormal=62,84,129",   // surface.selection #3e5481
		"ForegroundActive=148,180,234", // accent.primary #94b4ea
		"ForegroundLink=184,212,240",   // text.accent    #b8d4f0
		"ForegroundNormal=228,223,200", // text.primary   #e4dfc8
	} {
		if !strings.Contains(scheme, expected) {
			t.Fatalf("expected %q in the generated color scheme", expected)
		}
	}

	for _, group := range []string{
		"[Colors:Window]", "[Colors:View]", "[Colors:Button]", "[Colors:Selection]",
		"[Colors:Tooltip]", "[Colors:Complementary]", "[Colors:Header]",
		"[Colors:Header][Inactive]", "[ColorEffects:Disabled]", "[ColorEffects:Inactive]",
		"[WM]", "[General]", "[KDE]",
	} {
		if !strings.Contains(scheme, group+"\n") {
			t.Fatalf("expected group %s in the generated color scheme", group)
		}
	}

	// Selection uses the accepted-fill role, not the focus ring's accent.
	if !strings.Contains(scheme, "[Colors:Selection]\nBackgroundNormal=62,84,129\nBackgroundAlternate=58,79,122\n") {
		t.Fatal("expected Colors:Selection to use surface.selection")
	}
}

func TestSelectionAndDiskUsageColorsHaveVisibleContrast(t *testing.T) {
	resolved := resolveRepositoryTokens(t)
	tests := []struct {
		name       string
		foreground string
		background string
		minimum    float64
	}{
		{
			name:       "active selection",
			foreground: "semantic.color.surface.selection",
			background: "semantic.color.surface.default",
			minimum:    2.3,
		},
		{
			name:       "inactive selection",
			foreground: "semantic.color.surface.selection-inactive",
			background: "semantic.color.surface.default",
			minimum:    2,
		},
		{
			name:       "disk usage",
			foreground: "semantic.color.surface.disk-usage",
			background: "semantic.color.surface.window",
			minimum:    3,
		},
	}

	for _, tt := range tests {
		t.Run(tt.name, func(t *testing.T) {
			foreground, err := zedSemanticColor(resolved, tt.foreground)
			if err != nil {
				t.Fatalf("resolve %s: %v", tt.foreground, err)
			}
			background, err := zedSemanticColor(resolved, tt.background)
			if err != nil {
				t.Fatalf("resolve %s: %v", tt.background, err)
			}
			ratio := colorContrastRatio(foreground, background)
			if ratio < tt.minimum {
				t.Fatalf("%s contrast %.2f:1 is below the required %.1f:1", tt.name, ratio, tt.minimum)
			}
		})
	}
}

func colorContrastRatio(a, b ColorValue) float64 {
	luminance := func(c ColorValue) float64 {
		channel := func(value int) float64 {
			normalized := float64(value) / 255
			if normalized <= 0.04045 {
				return normalized / 12.92
			}
			return math.Pow((normalized+0.055)/1.055, 2.4)
		}
		return 0.2126*channel(c.R) + 0.7152*channel(c.G) + 0.0722*channel(c.B)
	}

	l1, l2 := luminance(a), luminance(b)
	if l1 < l2 {
		l1, l2 = l2, l1
	}
	return (l1 + 0.05) / (l2 + 0.05)
}

func TestKdeMetadataIsValidJsonAndMatchesFolderId(t *testing.T) {
	metadata, err := RenderPlasmaDesktopThemeMetadata()
	if err != nil {
		t.Fatalf("RenderPlasmaDesktopThemeMetadata failed: %v", err)
	}

	var parsed struct {
		KPackageStructure string `json:"KPackageStructure"`
		KPlugin           struct {
			ID   string `json:"Id"`
			Name string `json:"Name"`
		} `json:"KPlugin"`
	}
	if err := json.Unmarshal([]byte(metadata), &parsed); err != nil {
		t.Fatalf("metadata.json is not valid JSON: %v", err)
	}
	if parsed.KPackageStructure != "Plasma/Theme" {
		t.Fatalf("unexpected KPackageStructure: %q", parsed.KPackageStructure)
	}
	if parsed.KPlugin.ID != kdeColorSchemeID {
		t.Fatalf("KPlugin.Id %q must match the package directory %q", parsed.KPlugin.ID, kdeColorSchemeID)
	}

	plasmarc := RenderPlasmaDesktopThemeRc()
	if !strings.Contains(plasmarc, "FallbackTheme=default") {
		t.Fatal("expected plasmarc to fall back to stock Breeze")
	}
	if !strings.Contains(plasmarc, "name="+kdeColorSchemeID) {
		t.Fatal("expected plasmarc to name the generated theme")
	}
}

func TestKdeGeneratorReflectsTokenChangesAndRejectsMissingTokens(t *testing.T) {
	resolved := resolveRepositoryTokens(t)

	original := resolved.Tokens["semantic.color.surface.window"]
	resolved.Tokens["semantic.color.surface.window"] = &ResolvedToken{
		Path: "semantic.color.surface.window",
		Type: "color",
		Value: map[string]any{
			"colorSpace": "srgb",
			"components": []any{0.0, 0.0, 0.0},
			"hex":        "#010203",
		},
	}
	updated, err := RenderKdeColorScheme(resolved)
	if err != nil {
		t.Fatalf("RenderKdeColorScheme failed after token override: %v", err)
	}
	if !strings.Contains(updated, "BackgroundNormal=1,2,3") {
		t.Fatal("expected the overridden token value 1,2,3 in the generated scheme")
	}
	resolved.Tokens["semantic.color.surface.window"] = original

	delete(resolved.Tokens, "semantic.color.surface.window")
	if _, err := RenderKdeColorScheme(resolved); err == nil {
		t.Fatal("expected a missing semantic color token to return an error")
	}
}

func TestRunValidatesAndChecksKdeOutputs(t *testing.T) {
	root := moduleRoot(t)
	tmp := t.TempDir()

	kdeDir := filepath.Join(tmp, "kde")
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
		KdeOutDir:          kdeDir,
		BundleOut:          filepath.Join(tmp, "bundle.json"),
	}

	checkCfg := cfg
	checkCfg.CheckOnly = true
	if err := run(checkCfg); err == nil {
		t.Fatal("expected --check to fail before the KDE artifacts exist")
	}

	if err := run(cfg); err != nil {
		t.Fatalf("run write failed: %v", err)
	}
	if err := run(checkCfg); err != nil {
		t.Fatalf("run --check failed on fresh outputs: %v", err)
	}

	themeRoot := filepath.Join(kdeDir, "plasma", "desktoptheme", kdeColorSchemeID)
	for _, expected := range []string{
		filepath.Join(kdeDir, "color-schemes", kdeColorSchemeID+".colors"),
		filepath.Join(themeRoot, "colors"),
		filepath.Join(themeRoot, "metadata.json"),
		filepath.Join(themeRoot, "plasmarc"),
		filepath.Join(kdeDir, "konsole", kdeColorSchemeID+".colorscheme"),
	} {
		if _, err := os.Stat(expected); err != nil {
			t.Fatalf("expected generated file %s: %v", expected, err)
		}
	}

	if err := os.WriteFile(filepath.Join(themeRoot, "plasmarc"), []byte("[Theme]\nname=stale\n"), 0o644); err != nil {
		t.Fatal(err)
	}
	if err := run(checkCfg); err == nil {
		t.Fatal("expected --check to fail when a KDE artifact is stale")
	}
}
