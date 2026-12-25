package theme

import (
	"fmt"
	"image/color"
	"maps"
	"sort"
	"strconv"
	"strings"

	"github.com/actions-bot-builder/dotfiles/style-debugger-wails-fluidui/internal/tokens"
	"github.com/wailsapp/wails/v3/pkg/fluidui"
)

// EditorTokenMeta describes one editable color token in the Theme Editor.
type EditorTokenMeta struct {
	Name  string
	Label string
}

// EditorTokens lists the editable semantic tokens matching CommonUI's theme editor.
var EditorTokens = []EditorTokenMeta{
	{Name: "window", Label: "Window background"},
	{Name: "surface", Label: "Surface"},
	{Name: "combo-popup-surface", Label: "Combo field surface"},
	{Name: "combo-popup-background", Label: "Combo popup background"},
	{Name: "input-surface", Label: "Input surface"},
	{Name: "elevated", Label: "Elevated surface"},
	{Name: "raised", Label: "Raised surface"},
	{Name: "pressed", Label: "Dark palette step"},
	{Name: "focused", Label: "Focused surface"},
	{Name: "selection", Label: "Selection"},
	{Name: "selection-hover", Label: "Selection hover"},
	{Name: "selection-toggled-hover", Label: "Selection toggled hover"},
	{Name: "selection-inactive", Label: "Selection inactive"},
	{Name: "row-hover", Label: "Row hover"},
	{Name: "alternate-row", Label: "Alternate row"},
	{Name: "disk-usage", Label: "Disk usage"},
	{Name: "border", Label: "Border"},
	{Name: "border-subtle", Label: "Border subtle"},
	{Name: "border-hover", Label: "Accent hover"},
	{Name: "accent", Label: "Accent"},
	{Name: "accent-text", Label: "Accent text"},
	{Name: "text", Label: "Text"},
	{Name: "muted", Label: "Muted text"},
	{Name: "dim", Label: "Dim text"},
	{Name: "on-accent", Label: "Text on accent"},
	{Name: "success", Label: "Success"},
	{Name: "success-hover", Label: "Success hover"},
	{Name: "success-deep", Label: "Success deep"},
	{Name: "success-deep-hover", Label: "Success deep hover"},
	{Name: "danger", Label: "Danger"},
	{Name: "danger-hover", Label: "Danger hover"},
	{Name: "warning", Label: "Warning"},
	{Name: "warning-hover", Label: "Warning hover"},
	{Name: "warning-border", Label: "Warning border"},
	{Name: "orange", Label: "Orange"},
	{Name: "cyan", Label: "Cyan"},
	{Name: "teal", Label: "Teal"},
	{Name: "violet", Label: "Violet"},
	{Name: "violet-deep", Label: "Violet deep"},
	{Name: "rose", Label: "Rose"},
	{Name: "score-excellent-ink", Label: "Score excellent ink"},
	{Name: "error-surface", Label: "Error surface"},
}

// Config mirrors ThemeConfig in CommonUI so live overrides diff identically.
type Config struct {
	Colors           map[string]string
	ScoreColors      map[string]string
	BaseFontPx       float64
	HintIndentPx     float64
	CornerRadiusPx   float64
	ControlHeightPx  float64
	TableRowHeightPx float64
	CodeFontPx       float64
}

// Change describes one modified setting between two Config snapshots.
type Change struct {
	Label  string
	Before string
	After  string
}

// DefaultConfig returns Kanagawa Wave defaults sourced from generated tokens.
func DefaultConfig() Config {
	return Config{
		Colors: map[string]string{
			"window":                  tokens.ColorSurfaceWindowHex,
			"surface":                 tokens.ColorSurfaceDefaultHex,
			"combo-popup-surface":     tokens.ColorSurfaceComboPopupHex,
			"combo-popup-background":  tokens.ColorSurfaceComboPopupBackgroundHex,
			"input-surface":           tokens.ColorSurfaceInputHex,
			"elevated":                tokens.ColorSurfaceElevatedHex,
			"raised":                  tokens.ColorSurfaceRaisedHex,
			"pressed":                 tokens.ColorSurfacePressedHex,
			"focused":                 tokens.ColorSurfaceFocusedHex,
			"selection":               tokens.ColorSurfaceSelectionHex,
			"selection-hover":         tokens.ColorSurfaceSelectionHoverHex,
			"selection-toggled-hover": tokens.ColorSurfaceSelectionToggledHoverHex,
			"selection-inactive":      tokens.ColorSurfaceSelectionInactiveHex,
			"row-hover":               tokens.PaletteBgRowHoverHex,
			"alternate-row":           tokens.ColorSurfaceAlternateRowHex,
			"disk-usage":              tokens.ColorSurfaceDiskUsageHex,
			"border":                  tokens.ColorBorderDefaultHex,
			"border-subtle":           tokens.ColorBorderSubtleHex,
			"border-hover":            tokens.ColorBorderHoverHex,
			"accent":                  tokens.ColorAccentPrimaryHex,
			"accent-text":             tokens.ColorTextAccentHex,
			"text":                    tokens.ColorTextPrimaryHex,
			"muted":                   tokens.ColorTextSecondaryHex,
			"dim":                     tokens.ColorTextDimHex,
			"on-accent":               tokens.ColorTextOnAccentHex,
			"success":                 tokens.ColorAccentSuccessHex,
			"success-hover":           tokens.ColorAccentSuccessHoverHex,
			"success-deep":            tokens.ColorAccentSuccessDeepHex,
			"success-deep-hover":      tokens.ColorAccentSuccessDeepHoverHex,
			"danger":                  tokens.ColorAccentDangerHex,
			"danger-hover":            tokens.ColorAccentDangerHoverHex,
			"warning":                 tokens.ColorAccentWarningHex,
			"warning-hover":           tokens.ColorAccentWarningHoverHex,
			"warning-border":          tokens.ColorBorderWarningHex,
			"orange":                  tokens.ColorAccentOrangeHex,
			"cyan":                    tokens.ColorAccentInfoHex,
			"teal":                    tokens.ColorAccentTealHex,
			"violet":                  tokens.ColorAccentVioletHex,
			"violet-deep":             tokens.ColorAccentVioletDeepHex,
			"rose":                    tokens.ColorAccentRoseHex,
			"score-excellent-ink":     tokens.ColorScoreExcellentInkHex,
			"error-surface":           tokens.ColorSurfaceErrorHex,
		},
		ScoreColors: map[string]string{
			"5":   tokens.ColorAccentDangerHex,
			"7.5": tokens.ColorAccentOrangeHex,
			"8":   tokens.ColorScoreHighHex,
			"9":   tokens.ColorScoreExcellentHex,
			"10":  tokens.ColorScoreExceptionalHex,
		},
		BaseFontPx:       tokens.GeometryBaseFontPx,
		HintIndentPx:     tokens.GeometryHintIndentPx,
		CornerRadiusPx:   tokens.GeometryCornerRadiusPx,
		ControlHeightPx:  tokens.GeometryControlHeightPx,
		TableRowHeightPx: tokens.GeometryTableRowHeightPx,
		CodeFontPx:       tokens.GeometryCodeFontPx,
	}
}

// Clone returns an independent copy of cfg.
func (cfg Config) Clone() Config {
	return Config{
		Colors:           maps.Clone(cfg.Colors),
		ScoreColors:      maps.Clone(cfg.ScoreColors),
		BaseFontPx:       cfg.BaseFontPx,
		HintIndentPx:     cfg.HintIndentPx,
		CornerRadiusPx:   cfg.CornerRadiusPx,
		ControlHeightPx:  cfg.ControlHeightPx,
		TableRowHeightPx: cfg.TableRowHeightPx,
		CodeFontPx:       cfg.CodeFontPx,
	}
}

// Color resolves a named token from cfg with a generated fallback.
func (cfg Config) Color(name string, fallback color.NRGBA) color.NRGBA {
	if raw := cfg.Colors[name]; raw != "" {
		if c, err := ParseColor(raw); err == nil {
			return c
		}
	}
	return fallback
}

func (cfg Config) scoreColor(threshold string, fallback color.NRGBA) color.NRGBA {
	if raw := cfg.ScoreColors[threshold]; raw != "" {
		if c, err := ParseColor(raw); err == nil {
			return c
		}
	}
	return fallback
}

// DiffConfigs compares two Config snapshots for the save-confirmation dialog.
func DiffConfigs(before, after Config) []Change {
	var changes []Change
	for _, entry := range EditorTokens {
		b := strings.ToLower(before.Colors[entry.Name])
		a := strings.ToLower(after.Colors[entry.Name])
		if b != a {
			changes = append(changes, Change{Label: entry.Label, Before: b, After: a})
		}
	}

	thresholdSet := map[float64]struct{}{}
	for k := range before.ScoreColors {
		if v, err := strconv.ParseFloat(k, 64); err == nil {
			thresholdSet[v] = struct{}{}
		}
	}
	for k := range after.ScoreColors {
		if v, err := strconv.ParseFloat(k, 64); err == nil {
			thresholdSet[v] = struct{}{}
		}
	}
	thresholds := make([]float64, 0, len(thresholdSet))
	for v := range thresholdSet {
		thresholds = append(thresholds, v)
	}
	sort.Float64s(thresholds)

	findScore := func(scores map[string]string, target float64) string {
		for k, v := range scores {
			if parsed, err := strconv.ParseFloat(k, 64); err == nil && parsed == target {
				return strings.ToLower(v)
			}
		}
		return "unset"
	}
	for _, th := range thresholds {
		b := findScore(before.ScoreColors, th)
		a := findScore(after.ScoreColors, th)
		if b != a {
			changes = append(changes, Change{
				Label:  fmt.Sprintf("Score %g", th),
				Before: b,
				After:  a,
			})
		}
	}

	pushMetric := func(label string, b, a float64) {
		if b != a {
			changes = append(changes, Change{
				Label:  label,
				Before: fmt.Sprintf("%.0f px", b),
				After:  fmt.Sprintf("%.0f px", a),
			})
		}
	}
	pushMetric("Base font size", before.BaseFontPx, after.BaseFontPx)
	pushMetric("Help text indent", before.HintIndentPx, after.HintIndentPx)
	pushMetric("Corner radius", before.CornerRadiusPx, after.CornerRadiusPx)
	pushMetric("Control height", before.ControlHeightPx, after.ControlHeightPx)
	if before.TableRowHeightPx != after.TableRowHeightPx {
		formatRow := func(v float64) string {
			if v > 0 {
				return fmt.Sprintf("%.0f px", v)
			}
			return "automatic"
		}
		changes = append(changes, Change{
			Label:  "Table row height",
			Before: formatRow(before.TableRowHeightPx),
			After:  formatRow(after.TableRowHeightPx),
		})
	}
	pushMetric("Code font size", before.CodeFontPx, after.CodeFontPx)
	return changes
}

// ToFluidUITheme builds a fluidui.Theme from cfg using generated DTCG fallbacks.
func ToFluidUITheme(cfg Config, dark bool) fluidui.Theme {
	if !dark {
		t := fluidui.NeutralLight()
		primary := cfg.Color("accent", tokens.ColorAccentPrimary)
		t.Primary = Darker(primary, 1.35)
		t.Ring = t.Primary
		t.Radius = cfg.CornerRadiusPx
		return t
	}

	t := fluidui.NeutralDark()
	t.Dark = true
	t.Background = cfg.Color("window", tokens.ColorSurfaceWindow)
	t.Foreground = cfg.Color("text", tokens.ColorTextPrimary)
	t.Card = cfg.Color("surface", tokens.ColorSurfaceDefault)
	t.CardForeground = cfg.Color("text", tokens.ColorTextPrimary)
	t.Popover = cfg.Color("combo-popup-background", tokens.ColorSurfaceComboPopupBackground)
	t.PopoverForeground = cfg.Color("text", tokens.ColorTextPrimary)
	t.Primary = cfg.Color("accent", tokens.ColorAccentPrimary)
	t.PrimaryForeground = cfg.Color("on-accent", tokens.ColorTextOnAccent)
	t.Secondary = cfg.Color("raised", tokens.ColorSurfaceRaised)
	t.SecondaryForeground = cfg.Color("text", tokens.ColorTextPrimary)
	t.Muted = cfg.Color("elevated", tokens.ColorSurfaceElevated)
	t.MutedForeground = cfg.Color("muted", tokens.ColorTextSecondary)
	t.Accent = cfg.Color("focused", tokens.ColorSurfaceFocused)
	t.AccentForeground = cfg.Color("text", tokens.ColorTextPrimary)
	t.DestructiveForeground = cfg.Color("on-accent", tokens.ColorTextOnAccent)
	t.Border = cfg.Color("border", tokens.ColorBorderDefault)
	t.Input = cfg.Color("input-surface", tokens.ColorSurfaceInput)
	t.Ring = cfg.Color("accent", tokens.ColorAccentPrimary)
	t.Destructive = cfg.Color("danger", tokens.ColorAccentDanger)
	t.Chart = [5]color.NRGBA{
		cfg.scoreColor("5", tokens.ColorScoreLow),
		cfg.scoreColor("7.5", tokens.ColorScoreMid),
		cfg.scoreColor("8", tokens.ColorScoreGood),
		cfg.scoreColor("9", tokens.ColorScoreHigh),
		cfg.scoreColor("10", tokens.ColorScoreExcellent),
	}
	t.Sidebar = cfg.Color("surface", tokens.ColorSurfaceDefault)
	t.SidebarForeground = cfg.Color("text", tokens.ColorTextPrimary)
	t.SidebarPrimary = cfg.Color("accent", tokens.ColorAccentPrimary)
	t.SidebarPrimaryForeground = cfg.Color("on-accent", tokens.ColorTextOnAccent)
	t.SidebarAccent = cfg.Color("focused", tokens.ColorSurfaceFocused)
	t.SidebarAccentForeground = cfg.Color("text", tokens.ColorTextPrimary)
	t.SidebarBorder = cfg.Color("border-subtle", tokens.ColorBorderSubtle)
	t.SidebarRing = cfg.Color("accent", tokens.ColorAccentPrimary)
	t.Radius = cfg.CornerRadiusPx
	return t
}
