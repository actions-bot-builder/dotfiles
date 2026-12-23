package main

import (
	"os"
	"path/filepath"
	"strings"
	"testing"
)

func moduleRoot(t *testing.T) string {
	t.Helper()
	wd, err := os.Getwd()
	if err != nil {
		t.Fatal(err)
	}
	return filepath.Clean(filepath.Join(wd, "..", ".."))
}

func TestRepositoryTokensAndContractsAreValid(t *testing.T) {
	root := moduleRoot(t)
	schemasDir := filepath.Join(root, "..", "schemas")
	resolverPath := filepath.Join(root, "kanagawa-wave.resolver.json")
	contractsDir := filepath.Join(root, "contracts")

	v, err := NewValidator(schemasDir)
	if err != nil {
		t.Fatalf("NewValidator failed: %v", err)
	}

	resolved, err := ResolveFromFile(resolverPath, nil, v)
	if err != nil {
		t.Fatalf("ResolveFromFile failed: %v", err)
	}

	if len(resolved.Tokens) == 0 {
		t.Fatal("expected non-empty resolved tokens")
	}

	if err := v.ValidateContracts(contractsDir, resolved); err != nil {
		t.Fatalf("ValidateContracts failed: %v", err)
	}
	if err := v.ValidateAllTokenFiles(filepath.Join(root, "tokens")); err != nil {
		t.Fatalf("ValidateAllTokenFiles failed: %v", err)
	}

	// Spot-check key resolved references across all layers.
	c, err := extractColor(resolved.Tokens["semantic.color.surface.window"].Value)
	if err != nil || c.Hex != "#1c212b" {
		t.Fatalf("unexpected window color: %+v err=%v", c, err)
	}
	rh, err := extractColor(resolved.Tokens["semantic.color.surface.row-hover"].Value)
	if err != nil || rh.Alpha != 140 || rh.ArgbHex != "#8c254a5e" {
		t.Fatalf("unexpected row-hover color: %+v err=%v", rh, err)
	}
	bh, _, err := extractDimension(resolved.Tokens["component.button.height-compact"].Value)
	if err != nil || bh.Int != 24 {
		t.Fatalf("unexpected button.height-compact: %+v err=%v", bh, err)
	}
}

func TestThemeRolesUseSharedAliasesAndPreserveRowHoverAlpha(t *testing.T) {
	root := moduleRoot(t)
	v, err := NewValidator(filepath.Join(root, "..", "schemas"))
	if err != nil {
		t.Fatal(err)
	}
	resolved, err := ResolveFromFile(filepath.Join(root, "kanagawa-wave.resolver.json"), nil, v)
	if err != nil {
		t.Fatal(err)
	}
	aliases, err := LoadThemeAliases(filepath.Join(root, "theme-aliases.json"))
	if err != nil {
		t.Fatal(err)
	}
	contracts, err := v.loadContracts(filepath.Join(root, "contracts"), resolved)
	if err != nil {
		t.Fatal(err)
	}
	cpp, qml, err := renderThemeRoles(root, resolved, aliases, contracts)
	if err != nil {
		t.Fatal(err)
	}
	if strings.Contains(cpp, `ThemeToken{"@accent-hover"`) {
		t.Fatal("theme alias was generated as a second independent color")
	}
	for _, want := range []string{
		"readonly property color controlMeterTrack: pressed",
		"readonly property color controlTableHeaderBg: elevated",
		"readonly property int contractToastDefaultDurationMs: 4000",
		"readonly property real contractInputUnderlineRadiusPx: 2.5",
		"readonly property color accentHover: borderHover",
		"readonly property color errorText: dangerHover",
		"configuredColorWithAlpha(\"row-hover\", Tokens.colorSurfaceRowHover, Tokens.colorSurfaceRowHover.a)",
		"const value = Qt.color(configuredColor(name, fallback))",
	} {
		if !strings.Contains(qml, want) {
			t.Errorf("QML theme role output is missing %q", want)
		}
	}

	meter := contracts["meter"]
	meter.Geometry["height"] = "primitive.spacing.12"
	contracts["meter"] = meter
	cpp, qml, err = renderThemeRoles(root, resolved, aliases, contracts)
	if err != nil {
		t.Fatal(err)
	}
	for _, result := range []struct{ output, want string }{
		{cpp, "ContractMeterHeightPx = 12"},
		{qml, "contractMeterHeightPx: 12"},
		{cpp, "ContractMeterFaceLighteningPercent = 112"},
		{qml, "contractMeterFaceLighteningFactor: 1.12"},
	} {
		if !strings.Contains(result.output, result.want) {
			t.Errorf("generated output is missing %q", result.want)
		}
	}
	meter.Geometry["height"] = meter.Motion["indeterminate-slide"]
	if _, _, err := renderThemeRoles(root, resolved, aliases, contracts); err == nil ||
		!strings.Contains(err.Error(), "expected a dimension token") {
		t.Fatalf("expected meter height to reject a duration, got %v", err)
	}

}

func TestThemeRoleGeneratorRejectsDuplicateRoleNames(t *testing.T) {
	root := moduleRoot(t)
	v, err := NewValidator(filepath.Join(root, "..", "schemas"))
	if err != nil {
		t.Fatal(err)
	}
	resolved, err := ResolveFromFile(filepath.Join(root, "kanagawa-wave.resolver.json"), nil, v)
	if err != nil {
		t.Fatal(err)
	}
	aliases, err := LoadThemeAliases(filepath.Join(root, "theme-aliases.json"))
	if err != nil {
		t.Fatal(err)
	}
	roleData, err := os.ReadFile(filepath.Join(root, "theme-roles.json"))
	if err != nil {
		t.Fatal(err)
	}
	duplicate := append([]byte(nil), roleData[:len(roleData)-2]...)
	duplicate = append(duplicate, []byte(`,
  {"name":"accent","token":"semantic.color.accent.primary","qml":"duplicateAccent","role":"","label":""}
]`)...)
	tempRoot := t.TempDir()
	if err := os.WriteFile(filepath.Join(tempRoot, "theme-roles.json"), duplicate, 0o600); err != nil {
		t.Fatal(err)
	}
	if err := os.Symlink(filepath.Join(root, "contracts"), filepath.Join(tempRoot, "contracts")); err != nil {
		t.Fatal(err)
	}
	if _, _, err := renderThemeRoles(tempRoot, resolved, aliases, nil); err == nil {
		t.Fatal("expected duplicate theme role to fail validation")
	}
}

func TestUnreferencedTokenFilesAndColorConsistency(t *testing.T) {
	v, err := NewValidator(filepath.Join(moduleRoot(t), "..", "schemas"))
	if err != nil {
		t.Fatal(err)
	}

	tmp := t.TempDir()
	good := filepath.Join(tmp, "good.tokens.json")
	if err := os.WriteFile(good, []byte(`{
	  "surface": {
	    "bg": { "$type": "color", "$value": { "colorSpace": "srgb", "components": [0.1, 0.1, 0.1], "hex": "#1a1a1a" } }
	  }
	}`), 0o644); err != nil {
		t.Fatal(err)
	}
	if err := v.ValidateAllTokenFiles(tmp); err != nil {
		t.Fatalf("expected a well-formed unreferenced token file to pass: %v", err)
	}

	mismatch := filepath.Join(tmp, "mismatch.tokens.json")
	if err := os.WriteFile(mismatch, []byte(`{
	  "surface": {
	    "bg": { "$type": "color", "$value": { "colorSpace": "srgb", "components": [0, 1, 0], "hex": "#ff0000" } }
	  }
	}`), 0o644); err != nil {
		t.Fatal(err)
	}
	if err := v.ValidateAllTokenFiles(tmp); err == nil || !strings.Contains(err.Error(), "disagrees") {
		t.Fatalf("expected a hex/components mismatch to fail, got: %v", err)
	}
}

func TestContractSchemaRejectsUnknownSections(t *testing.T) {
	root := moduleRoot(t)
	v, err := NewValidator(filepath.Join(root, "..", "schemas"))
	if err != nil {
		t.Fatal(err)
	}
	resolverPath := filepath.Join(root, "kanagawa-wave.resolver.json")
	resolved, err := ResolveFromFile(resolverPath, nil, v)
	if err != nil {
		t.Fatal(err)
	}

	tmp := t.TempDir()
	if err := os.WriteFile(filepath.Join(tmp, "typo.yaml"), []byte("component: Button\ncolrs:\n  surface: semantic.color.surface.default\n"), 0o644); err != nil {
		t.Fatal(err)
	}
	if err := v.ValidateContracts(tmp, resolved); err == nil {
		t.Fatal("expected an unknown contract section to fail schema validation")
	}
}

func TestSchemaRejectsInvalidTokens(t *testing.T) {
	root := moduleRoot(t)
	v, err := NewValidator(filepath.Join(root, "..", "schemas"))
	if err != nil {
		t.Fatal(err)
	}

	invalidHex := `{
	  "bad": {
	    "$type": "color",
	    "$value": {
	      "colorSpace": "srgb",
	      "components": [1, 0, 0],
	      "hex": "#ff00"
	    }
	  }
	}`
	if _, err := v.ValidateFormatBytes("invalid-hex.tokens.json", []byte(invalidHex)); err == nil {
		t.Fatal("expected schema validation to reject 4-digit hex")
	}

	bothValueAndRef := `{
	  "bad": {
	    "$type": "color",
	    "$value": "{a.b}",
	    "$ref": "#/a/b"
	  }
	}`
	if _, err := v.ValidateFormatBytes("both.tokens.json", []byte(bothValueAndRef)); err == nil {
		t.Fatal("expected schema validation to reject $value + $ref")
	}

	badPointer := `{
	  "bad": {
	    "$type": "color",
	    "$ref": "#/a~2b"
	  }
	}`
	if _, err := v.ValidateFormatBytes("bad-ptr.tokens.json", []byte(badPointer)); err == nil {
		t.Fatal("expected schema validation to reject invalid RFC 6901 escape")
	}
}

func TestResolutionModifiersAndCycles(t *testing.T) {
	root := moduleRoot(t)
	v, err := NewValidator(filepath.Join(root, "..", "schemas"))
	if err != nil {
		t.Fatal(err)
	}

	tmp := t.TempDir()
	baseFile := filepath.Join(tmp, "base.tokens.json")
	darkFile := filepath.Join(tmp, "dark.tokens.json")
	lightFile := filepath.Join(tmp, "light.tokens.json")
	resolverFile := filepath.Join(tmp, "test.resolver.json")

	if err := os.WriteFile(baseFile, []byte(`{
	  "surface": {
	    "bg": { "$type": "color", "$value": { "colorSpace": "srgb", "components": [0, 0, 0], "hex": "#000000" } }
	  },
	  "alias": {
	    "bg": { "$type": "color", "$value": "{surface.bg}" }
	  }
	}`), 0o644); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(darkFile, []byte(`{
	  "surface": {
	    "bg": { "$type": "color", "$value": { "colorSpace": "srgb", "components": [0.1, 0.1, 0.1], "hex": "#1a1a1a" } }
	  }
	}`), 0o644); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(lightFile, []byte(`{
	  "surface": {
	    "bg": { "$type": "color", "$value": { "colorSpace": "srgb", "components": [1, 1, 1], "hex": "#ffffff" } }
	  }
	}`), 0o644); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(resolverFile, []byte(`{
	  "version": "2025.10",
	  "sets": {
	    "base": { "sources": [{ "$ref": "./base.tokens.json" }] }
	  },
	  "modifiers": {
	    "theme": {
	      "default": "dark",
	      "contexts": {
	        "dark": [{ "$ref": "./dark.tokens.json" }],
	        "light": [{ "$ref": "./light.tokens.json" }]
	      }
	    }
	  },
	  "resolutionOrder": [
	    { "$ref": "#/sets/base" },
	    { "$ref": "#/modifiers/theme" }
	  ]
	}`), 0o644); err != nil {
		t.Fatal(err)
	}

	darkResolved, err := ResolveFromFile(resolverFile, nil, v)
	if err != nil {
		t.Fatal(err)
	}
	dc, _ := extractColor(darkResolved.Tokens["alias.bg"].Value)
	if dc.Hex != "#1a1a1a" {
		t.Fatalf("expected #1a1a1a for default dark context, got %s", dc.Hex)
	}

	lightResolved, err := ResolveFromFile(resolverFile, map[string]string{"theme": "light"}, v)
	if err != nil {
		t.Fatal(err)
	}
	lc, _ := extractColor(lightResolved.Tokens["alias.bg"].Value)
	if lc.Hex != "#ffffff" {
		t.Fatalf("expected #ffffff for light context, got %s", lc.Hex)
	}

	// Cycle detection
	cycleFile := filepath.Join(tmp, "cycle.tokens.json")
	cycleResolver := filepath.Join(tmp, "cycle.resolver.json")
	if err := os.WriteFile(cycleFile, []byte(`{
	  "a": { "$type": "color", "$value": "{b}" },
	  "b": { "$type": "color", "$value": "{a}" }
	}`), 0o644); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(cycleResolver, []byte(`{
	  "version": "2025.10",
	  "sets": { "cycle": { "sources": [{ "$ref": "./cycle.tokens.json" }] } },
	  "resolutionOrder": [{ "$ref": "#/sets/cycle" }]
	}`), 0o644); err != nil {
		t.Fatal(err)
	}
	if _, err := ResolveFromFile(cycleResolver, nil, v); err == nil || !strings.Contains(err.Error(), "cyclic") {
		t.Fatalf("expected cycle error, got: %v", err)
	}
}

func TestTokenBundleNestsEveryTokenWithoutConflicts(t *testing.T) {
	root := moduleRoot(t)
	v, err := NewValidator(filepath.Join(root, "..", "schemas"))
	if err != nil {
		t.Fatal(err)
	}
	resolved, err := ResolveFromFile(filepath.Join(root, "kanagawa-wave.resolver.json"), nil, v)
	if err != nil {
		t.Fatal(err)
	}

	first, err := RenderBundle(resolved)
	if err != nil {
		t.Fatal(err)
	}
	second, err := RenderBundle(resolved)
	if err != nil {
		t.Fatal(err)
	}
	if first != second {
		t.Fatal("RenderBundle output is not deterministic")
	}

	// Design tools get plain values: a hex string for a colour and a unit for
	// a dimension, rather than DTCG's colour/dimension objects.
	for _, needle := range []string{
		`"value": "#1c212b"`,
		`"type": "color"`,
		`"value": "24px"`,
		`"type": "dimension"`,
	} {
		if !strings.Contains(first, needle) {
			t.Fatalf("missing expected bundle entry %q", needle)
		}
	}
	// The repository's token names must nest cleanly; a fallback entry means a
	// token and a group share a path and one of them needs renaming.
	if strings.Contains(first, `"$flat"`) {
		t.Fatal("token names collide with groups; the bundle had to fall back to flat keys")
	}
}

func TestGeneratedOutputsAreDeterministicAndComplete(t *testing.T) {
	root := moduleRoot(t)
	v, err := NewValidator(filepath.Join(root, "..", "schemas"))
	if err != nil {
		t.Fatal(err)
	}
	resolved, err := ResolveFromFile(filepath.Join(root, "kanagawa-wave.resolver.json"), nil, v)
	if err != nil {
		t.Fatal(err)
	}

	cpp1 := RenderCpp(resolved)
	cpp2 := RenderCpp(resolved)
	if cpp1 != cpp2 {
		t.Fatal("RenderCpp output is not deterministic")
	}
	for _, needle := range []string{
		"namespace CommonUi::DesignTokens",
		"inline constexpr char BgWindow[] = \"#1c212b\";",
		"inline constexpr int Space8 = 8;",
		"inline constexpr int SurfaceRowHoverAlpha = 140;",
		"inline constexpr int RowHeightThumbnail = 56;",
		"inline constexpr double ScoreThresholdMid = 7.5;",
	} {
		if !strings.Contains(cpp1, needle) {
			t.Fatalf("missing expected C++ declaration %q", needle)
		}
	}

	qml := RenderQml(resolved)
	for _, needle := range []string{
		"pragma Singleton",
		"readonly property color colorSurfaceWindow: \"#1c212b\"",
		"readonly property color colorSurfaceRowHover: \"#8c254a5e\"",
		"readonly property int meterHeight: 8",
		"readonly property int listRowHeightMedium: 36",
	} {
		if !strings.Contains(qml, needle) {
			t.Fatalf("missing expected QML declaration %q", needle)
		}
	}

	py := RenderPython(resolved)
	if !strings.Contains(py, "\"corner_radius_px\": 5") {
		t.Fatalf("missing corner_radius_px in Python output")
	}

	rs := RenderRust(resolved)
	if !strings.Contains(rs, "pub const SURFACE_WINDOW: &str = \"#1c212b\";") {
		t.Fatalf("missing SURFACE_WINDOW in Rust output")
	}

	slint := RenderSlint(resolved)
	slint2 := RenderSlint(resolved)
	if slint != slint2 {
		t.Fatal("RenderSlint output is not deterministic")
	}
	for _, needle := range []string{
		"export global DesignTokens",
		"out property <color> colorSurfaceWindow: #1c212b;",
		// Slint is #rrggbbaa, unlike Qt's #aarrggbb.
		"out property <color> colorSurfaceRowHover: #254a5e8c;",
		"out property <length> space8: 8px;",
		"out property <length> listRowHeightMedium: 36px;",
		"out property <int> windowShadowAlpha: 72;",
		"out property <string> fontFamilyMono:",
	} {
		if !strings.Contains(slint, needle) {
			t.Fatalf("missing expected Slint declaration %q", needle)
		}
	}

	// Every semantic colour must reach the Slint global; a name collision panics
	// in the renderer, so this also guards the generated property namespace.
	colorCount := 0
	for path := range resolved.Tokens {
		if strings.HasPrefix(path, "semantic.color.") {
			colorCount++
		}
	}
	if got := strings.Count(slint, "out property <color> color"); got != colorCount {
		t.Fatalf("Slint global declares %d semantic colours, resolved tokens have %d", got, colorCount)
	}
}

func TestContractNamesAndRenderingValidation(t *testing.T) {
	root := moduleRoot(t)
	v, err := NewValidator(filepath.Join(root, "..", "schemas"))
	if err != nil {
		t.Fatal(err)
	}
	resolved, err := ResolveFromFile(filepath.Join(root, "kanagawa-wave.resolver.json"), nil, v)
	if err != nil {
		t.Fatal(err)
	}
	aliases, err := LoadThemeAliases(filepath.Join(root, "theme-aliases.json"))
	if err != nil {
		t.Fatal(err)
	}
	for name, fixture := range map[string]map[string]string{
		"unknown rendering key":   {"meter.yaml": "component: Meter\nrendering: {typo: ignored}\n"},
		"invalid font weight":     {"button.yaml": "component: Button\nrendering: {font-weight: medium}\n"},
		"duplicate contract name": {"meter.yaml": "component: Meter\n", "meter.yml": "component: Meter\n"},
	} {
		t.Run(name, func(t *testing.T) {
			dir := t.TempDir()
			for name, content := range fixture {
				if err := os.WriteFile(filepath.Join(dir, name), []byte(content), 0o644); err != nil {
					t.Fatal(err)
				}
			}
			if _, err := v.loadContracts(dir, resolved); err == nil {
				t.Fatal("invalid contract was accepted")
			}
		})
	}
	const color = "semantic.color.surface.window"
	contracts := map[string]componentContract{
		"test": {Colors: map[string]string{"foo-bar": color, "fooBar": color}},
	}
	if _, _, err := renderThemeRoles(root, resolved, aliases, contracts); err == nil ||
		!strings.Contains(err.Error(), "both generate") {
		t.Fatalf("expected generated identifier collision: %v", err)
	}
}

func TestContractDurationRoundingAndType(t *testing.T) {
	for _, test := range []struct {
		value float64
		unit  string
		want  int64
	}{
		{1.15, "s", 1150},
		{0.12, "s", 120},
		{120, "ms", 120},
		{1.5, "ms", 2},
	} {
		token := &ResolvedToken{Type: "duration", Value: map[string]any{"value": test.value, "unit": test.unit}}
		number, err := contractMeasurement(token, "duration", "ms")
		if err != nil || number.IsFloat || number.Int != test.want {
			t.Errorf("%v: got %v, %v", test, number, err)
		}
		token.Type = "dimension"
		if _, err := contractMeasurement(token, "duration", "ms"); err == nil {
			t.Errorf("%v: dimension accepted as a duration", test)
		}
	}
}
