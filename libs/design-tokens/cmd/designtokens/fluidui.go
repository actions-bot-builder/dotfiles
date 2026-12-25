// Renders Wails v3.2.0 FluidUI/Constructor theme JSON and Go token constants.

package main

import (
	"bytes"
	"encoding/json"
	"fmt"
	"go/format"
	"sort"
	"strconv"
	"strings"
)

// fluidUIThemeDoc uses the verified skins.ParseTheme schema fields accepted by
// Wails v3.2.0 FluidUI and Constructor (`extends`, `tokens`, `dark`, `metrics`).
// Kanagawa Wave's complete FluidUI color palette and available component
// metrics are emitted from resolved DTCG tokens.
type fluidUIThemeDoc struct {
	Extends string            `json:"extends"`
	Tokens  map[string]string `json:"tokens"`
	Dark    map[string]string `json:"dark"`
	Metrics map[string]any    `json:"metrics"`
}

// RenderFluidUIThemeJSON emits a Constructor/FluidUI theme file consumable by
// `skins.ParseTheme` and `views/themes/kanagawa-wave.theme.json`.
func RenderFluidUIThemeJSON(resolved *ResolvedDocument) (string, error) {
	if resolved == nil {
		return "", fmt.Errorf("missing resolved document")
	}

	colorPaths := map[string]string{
		"background":               "semantic.color.surface.window",
		"foreground":               "semantic.color.text.primary",
		"card":                     "semantic.color.surface.default",
		"cardForeground":           "semantic.color.text.primary",
		"popover":                  "semantic.color.surface.combo-popup-background",
		"popoverForeground":        "semantic.color.text.primary",
		"primary":                  "semantic.color.accent.primary",
		"primaryForeground":        "semantic.color.text.on-accent",
		"secondary":                "semantic.color.surface.raised",
		"secondaryForeground":      "semantic.color.text.primary",
		"muted":                    "semantic.color.surface.elevated",
		"mutedForeground":          "semantic.color.text.secondary",
		"accent":                   "semantic.color.surface.focused",
		"accentForeground":         "semantic.color.text.primary",
		"destructive":              "semantic.color.accent.danger",
		"destructiveForeground":    "semantic.color.text.on-accent",
		"border":                   "semantic.color.border.default",
		"input":                    "semantic.color.surface.input",
		"ring":                     "semantic.color.border.active",
		"chart1":                   "semantic.color.score.low",
		"chart2":                   "semantic.color.score.mid",
		"chart3":                   "semantic.color.score.good",
		"chart4":                   "semantic.color.score.high",
		"chart5":                   "semantic.color.score.excellent",
		"sidebar":                  "semantic.color.surface.default",
		"sidebarForeground":        "semantic.color.text.primary",
		"sidebarPrimary":           "semantic.color.accent.primary",
		"sidebarPrimaryForeground": "semantic.color.text.on-accent",
		"sidebarAccent":            "semantic.color.surface.focused",
		"sidebarAccentForeground":  "semantic.color.text.primary",
		"sidebarBorder":            "semantic.color.border.subtle",
		"sidebarRing":              "semantic.color.border.active",
	}
	darkTokens := make(map[string]string, len(colorPaths))
	for name, path := range colorPaths {
		value, err := zedSemanticColor(resolved, path)
		if err != nil {
			return "", fmt.Errorf("fluidui theme %s (%s): %w", name, path, err)
		}
		darkTokens[name] = value.Hex
	}

	radiusTok, ok := resolved.Tokens["semantic.geometry.corner-radius-px"]
	if !ok {
		return "", fmt.Errorf("missing design token %q", "semantic.geometry.corner-radius-px")
	}
	radiusNum, radiusUnit, err := extractDimension(radiusTok.Value)
	if err != nil {
		return "", fmt.Errorf("fluidui theme corner-radius-px: %w", err)
	}
	if radiusUnit == "" {
		radiusUnit = "px"
	}

	metricPaths := map[string]string{
		"buttonHeight":   "component.button.height-compact",
		"controlHeight":  "semantic.geometry.control-height-px",
		"toggleHeight":   "semantic.geometry.control-height-px",
		"tabHeight":      "semantic.geometry.control-height-px",
		"tabListHeight":  "semantic.geometry.control-height-px",
		"tabListGap":     "component.tabs.gap",
		"textSize":       "semantic.font.size.base",
		"progressHeight": "component.progress.height",
		"checkboxSize":   "component.choice.checkbox-size",
		"radioSize":      "component.choice.radio-size",
		"menuFontSize":   "semantic.font.size.base",
		"editorFontSize": "semantic.geometry.code-font-px",
		"controlRadius":  "semantic.geometry.radius-base",
		"gap":            "component.tabs.gap",
	}
	metrics := make(map[string]any, len(metricPaths))
	for name, path := range metricPaths {
		token, ok := resolved.Tokens[path]
		if !ok {
			return "", fmt.Errorf("missing design token %q", path)
		}
		number, _, err := extractDimension(token.Value)
		if err != nil {
			return "", fmt.Errorf("fluidui metric %s (%s): %w", name, path, err)
		}
		value, err := strconv.ParseFloat(number.Raw, 64)
		if err != nil {
			return "", fmt.Errorf("fluidui metric %s (%s): %w", name, path, err)
		}
		metrics[name] = value
	}

	doc := fluidUIThemeDoc{
		Extends: "borealis",
		Tokens: map[string]string{
			"primary": darkTokens["primary"],
			"ring":    "{primary}",
			"radius":  radiusNum.Raw + radiusUnit,
		},
		Dark:    darkTokens,
		Metrics: metrics,
	}

	var buf bytes.Buffer
	enc := json.NewEncoder(&buf)
	enc.SetEscapeHTML(false)
	enc.SetIndent("", "  ")
	if err := enc.Encode(doc); err != nil {
		return "", fmt.Errorf("marshal FluidUI theme: %w", err)
	}
	return buf.String(), nil
}

// RenderFluidUIGo emits a pure-stdlib Go package (`package tokens`) carrying
// every resolved DTCG color (both hex string and color.NRGBA), dimension,
// radius, spacing, typography scale, motion duration, and component constant.
func RenderFluidUIGo(resolved *ResolvedDocument) (string, error) {
	if resolved == nil {
		return "", fmt.Errorf("missing resolved document")
	}

	var buf bytes.Buffer
	buf.WriteString("// Code generated by scripts/gen-design-tokens.sh; DO NOT EDIT.\n")
	buf.WriteString("// Resolved CommonUI DTCG 2025.10 tokens for Wails v3.2.0 FluidUI.\n\n")
	buf.WriteString("package tokens\n\n")
	buf.WriteString("import \"image/color\"\n\n")

	declared := make(map[string]string)
	claim := func(ident, source string) error {
		if prev, exists := declared[ident]; exists {
			return fmt.Errorf("fluidui Go token %q collides (%s vs %s)", ident, prev, source)
		}
		declared[ident] = source
		return nil
	}

	paths := sortedTokenPaths(resolved)

	// Primitive palette
	buf.WriteString("// Primitive palette colors.\n")
	for _, p := range paths {
		name, ok := strings.CutPrefix(p, "primitive.color.")
		if !ok {
			continue
		}
		c, err := extractColor(resolved.Tokens[p].Value)
		if err != nil {
			return "", fmt.Errorf("token %q: %w", p, err)
		}
		ident := "Palette" + toPascalCase(name)
		if err := claim(ident, p); err != nil {
			return "", err
		}
		if err := claim(ident+"Hex", p); err != nil {
			return "", err
		}
		fmt.Fprintf(&buf, "const %sHex = %q\n", ident, c.Hex)
		fmt.Fprintf(&buf, "var %s = color.NRGBA{R: %d, G: %d, B: %d, A: %d}\n", ident, c.R, c.G, c.B, c.Alpha)
	}
	buf.WriteString("\n")

	// Semantic colors
	buf.WriteString("// Semantic colors.\n")
	for _, p := range paths {
		name, ok := strings.CutPrefix(p, "semantic.color.")
		if !ok {
			continue
		}
		c, err := extractColor(resolved.Tokens[p].Value)
		if err != nil {
			return "", fmt.Errorf("token %q: %w", p, err)
		}
		ident := "Color" + toPascalCase(name)
		if err := claim(ident, p); err != nil {
			return "", err
		}
		if err := claim(ident+"Hex", p); err != nil {
			return "", err
		}
		fmt.Fprintf(&buf, "const %sHex = %q\n", ident, c.Hex)
		fmt.Fprintf(&buf, "var %s = color.NRGBA{R: %d, G: %d, B: %d, A: %d}\n", ident, c.R, c.G, c.B, c.Alpha)
	}
	buf.WriteString("\n")

	// Primitive spacing
	buf.WriteString("// Primitive spacing scale (logical pixels).\nconst (\n")
	for _, p := range paths {
		name, ok := strings.CutPrefix(p, "primitive.spacing.")
		if !ok {
			continue
		}
		num, _, err := extractDimension(resolved.Tokens[p].Value)
		if err != nil {
			return "", fmt.Errorf("token %q: %w", p, err)
		}
		ident := "Space" + toPascalCase(name)
		if err := claim(ident, p); err != nil {
			return "", err
		}
		fmt.Fprintf(&buf, "\t%s float64 = %s\n", ident, formatFloatLiteral(num.Raw))
	}
	buf.WriteString(")\n\n")

	// Primitive radii
	buf.WriteString("// Primitive corner radius scale (logical pixels).\nconst (\n")
	for _, p := range paths {
		name, ok := strings.CutPrefix(p, "primitive.radius.")
		if !ok {
			continue
		}
		num, _, err := extractDimension(resolved.Tokens[p].Value)
		if err != nil {
			return "", fmt.Errorf("token %q: %w", p, err)
		}
		ident := "Radius" + toPascalCase(name)
		if err := claim(ident, p); err != nil {
			return "", err
		}
		fmt.Fprintf(&buf, "\t%s float64 = %s\n", ident, formatFloatLiteral(num.Raw))
	}
	buf.WriteString(")\n\n")

	// Font families
	buf.WriteString("// Font family stacks.\n")
	for _, p := range paths {
		name, ok := strings.CutPrefix(p, "primitive.font.family.")
		if !ok {
			continue
		}
		families, _ := resolved.Tokens[p].Value.([]any)
		quoted := make([]string, 0, len(families))
		for _, item := range families {
			quoted = append(quoted, fmt.Sprintf("%q", fmt.Sprint(item)))
		}
		ident := "FontFamily" + toPascalCase(name)
		if err := claim(ident, p); err != nil {
			return "", err
		}
		fmt.Fprintf(&buf, "var %s = []string{%s}\n", ident, strings.Join(quoted, ", "))
	}
	buf.WriteString("\n")

	// Font weights
	buf.WriteString("// Font weights.\nconst (\n")
	for _, p := range paths {
		name, ok := strings.CutPrefix(p, "primitive.font.weight.")
		if !ok {
			continue
		}
		num, err := extractNumber(resolved.Tokens[p].Value)
		if err != nil {
			return "", fmt.Errorf("token %q: %w", p, err)
		}
		ident := "FontWeight" + toPascalCase(name)
		if err := claim(ident, p); err != nil {
			return "", err
		}
		fmt.Fprintf(&buf, "\t%s int = %s\n", ident, num.Raw)
	}
	buf.WriteString(")\n\n")

	// Font sizes
	buf.WriteString("// Semantic font sizes (logical pixels).\nconst (\n")
	for _, p := range paths {
		name, ok := strings.CutPrefix(p, "semantic.font.size.")
		if !ok {
			continue
		}
		num, _, err := extractDimension(resolved.Tokens[p].Value)
		if err != nil {
			return "", fmt.Errorf("token %q: %w", p, err)
		}
		ident := "FontSize" + toPascalCase(name)
		if err := claim(ident, p); err != nil {
			return "", err
		}
		fmt.Fprintf(&buf, "\t%s float64 = %s\n", ident, formatFloatLiteral(num.Raw))
	}
	buf.WriteString(")\n\n")

	// Semantic geometry
	buf.WriteString("// Semantic geometry defaults (logical pixels).\nconst (\n")
	for _, p := range paths {
		name, ok := strings.CutPrefix(p, "semantic.geometry.")
		if !ok {
			continue
		}
		num, _, err := extractDimension(resolved.Tokens[p].Value)
		if err != nil {
			return "", fmt.Errorf("token %q: %w", p, err)
		}
		ident := "Geometry" + toPascalCase(name)
		if err := claim(ident, p); err != nil {
			return "", err
		}
		fmt.Fprintf(&buf, "\t%s float64 = %s\n", ident, formatFloatLiteral(num.Raw))
	}
	buf.WriteString(")\n\n")

	// Motion durations
	buf.WriteString("// Motion durations (milliseconds).\nconst (\n")
	for _, p := range paths {
		name, ok := strings.CutPrefix(p, "primitive.motion.duration.")
		if !ok {
			continue
		}
		num, err := contractMeasurement(resolved.Tokens[p], "duration", "ms")
		if err != nil {
			return "", fmt.Errorf("token %q: %w", p, err)
		}
		ident := "MotionDuration" + toPascalCase(name) + "Ms"
		if err := claim(ident, p); err != nil {
			return "", err
		}
		fmt.Fprintf(&buf, "\t%s int = %d\n", ident, num.Int)
	}
	buf.WriteString(")\n\n")

	// Component tokens
	buf.WriteString("// Component-level tokens.\n")
	components := collectComponentGroups(resolved)
	compNames := make([]string, 0, len(components))
	for name := range components {
		compNames = append(compNames, name)
	}
	sort.Strings(compNames)
	for _, comp := range compNames {
		for _, tok := range components[comp] {
			field := strings.TrimPrefix(tok.Path, "component."+comp+".")
			ident := toPascalCase(comp) + toPascalCase(field)
			if err := claim(ident, tok.Path); err != nil {
				return "", err
			}
			switch tok.Type {
			case "color":
				c, err := extractColor(tok.Value)
				if err != nil {
					return "", fmt.Errorf("token %q: %w", tok.Path, err)
				}
				if err := claim(ident+"Hex", tok.Path); err != nil {
					return "", err
				}
				fmt.Fprintf(&buf, "const %sHex = %q\n", ident, c.Hex)
				fmt.Fprintf(&buf, "var %s = color.NRGBA{R: %d, G: %d, B: %d, A: %d}\n", ident, c.R, c.G, c.B, c.Alpha)
			case "dimension":
				num, _, err := extractDimension(tok.Value)
				if err != nil {
					return "", fmt.Errorf("token %q: %w", tok.Path, err)
				}
				fmt.Fprintf(&buf, "const %s float64 = %s\n", ident, formatFloatLiteral(num.Raw))
			case "number":
				num, err := extractNumber(tok.Value)
				if err != nil {
					return "", fmt.Errorf("token %q: %w", tok.Path, err)
				}
				if num.IsFloat {
					fmt.Fprintf(&buf, "const %s float64 = %s\n", ident, formatFloatLiteral(num.Raw))
				} else {
					fmt.Fprintf(&buf, "const %s int = %s\n", ident, num.Raw)
				}
			case "duration":
				num, err := contractMeasurement(tok, "duration", "ms")
				if err != nil {
					return "", fmt.Errorf("token %q: %w", tok.Path, err)
				}
				fmt.Fprintf(&buf, "const %sMs int = %d\n", ident, num.Int)
			}
		}
	}

	formatted, err := format.Source(buf.Bytes())
	if err != nil {
		return "", fmt.Errorf("format generated FluidUI tokens: %w", err)
	}
	return string(formatted), nil
}
