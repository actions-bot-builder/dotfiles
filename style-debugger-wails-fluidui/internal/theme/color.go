// Package theme provides CommonUI color math, WCAG contrast helpers,
// deterministic tag styling, score band helpers, and live fluidui.Theme
// construction backed exclusively by generated DTCG design tokens.
package theme

import (
	"fmt"
	"image/color"
	"math"
	"regexp"
	"sort"
	"strconv"
	"strings"

	"github.com/actions-bot-builder/dotfiles/style-debugger-wails-fluidui/internal/tokens"
)

// TagStyle carries the resolved fill, border, and ink colors for a tag chip.
type TagStyle struct {
	Bg     color.NRGBA
	Border color.NRGBA
	Text   color.NRGBA
}

// Hsv represents a color in HSV space (H in [0, 360), S/V in [0, 1]).
type Hsv struct {
	H, S, V float64
}

var hexPattern = regexp.MustCompile(`^#([0-9a-fA-F]{3,8})$`)

func clampByte(v float64) uint8 {
	r := math.Round(v)
	if r < 0 {
		return 0
	}
	if r > 255 {
		return 255
	}
	return uint8(r)
}

func parseHexByte(s string) (uint8, error) {
	v, err := strconv.ParseUint(s, 16, 8)
	return uint8(v), err
}

// ParseColor parses #RGB, #RGBA, #RRGGBB, or #RRGGBBAA into color.NRGBA.
func ParseColor(input string) (color.NRGBA, error) {
	value := strings.TrimSpace(input)
	m := hexPattern.FindStringSubmatch(value)
	if m == nil {
		return color.NRGBA{}, fmt.Errorf("unsupported colour: %s", input)
	}
	digits := m[1]
	switch len(digits) {
	case 3, 4:
		r, err := parseHexByte(digits[0:1] + digits[0:1])
		if err != nil {
			return color.NRGBA{}, err
		}
		g, err := parseHexByte(digits[1:2] + digits[1:2])
		if err != nil {
			return color.NRGBA{}, err
		}
		b, err := parseHexByte(digits[2:3] + digits[2:3])
		if err != nil {
			return color.NRGBA{}, err
		}
		a := uint8(255)
		if len(digits) == 4 {
			a, err = parseHexByte(digits[3:4] + digits[3:4])
			if err != nil {
				return color.NRGBA{}, err
			}
		}
		return color.NRGBA{R: r, G: g, B: b, A: a}, nil
	case 6, 8:
		r, err := parseHexByte(digits[0:2])
		if err != nil {
			return color.NRGBA{}, err
		}
		g, err := parseHexByte(digits[2:4])
		if err != nil {
			return color.NRGBA{}, err
		}
		b, err := parseHexByte(digits[4:6])
		if err != nil {
			return color.NRGBA{}, err
		}
		a := uint8(255)
		if len(digits) == 8 {
			a, err = parseHexByte(digits[6:8])
			if err != nil {
				return color.NRGBA{}, err
			}
		}
		return color.NRGBA{R: r, G: g, B: b, A: a}, nil
	default:
		return color.NRGBA{}, fmt.Errorf("unsupported colour: %s", input)
	}
}

// ParseHexColor normalises user hex input (including 0xRRGGBB or embedded #hex).
func ParseHexColor(text string) (string, bool) {
	trimmed := strings.TrimSpace(text)
	if trimmed == "" || len(trimmed) > 60 {
		return "", false
	}
	if m := hexPattern.FindStringSubmatch(trimmed); m != nil {
		if l := len(m[1]); l == 3 || l == 4 || l == 6 || l == 8 {
			if c, err := ParseColor(trimmed); err == nil {
				return ToHexUpper(c), true
			}
		}
	}
	if strings.HasPrefix(strings.ToLower(trimmed), "0x") && (len(trimmed) == 8 || len(trimmed) == 10) {
		if c, err := ParseColor("#" + trimmed[2:]); err == nil {
			return ToHexUpper(c), true
		}
	}
	return "", false
}

// ToHex formats c as lowercase #rrggbb or #rrggbbaa when translucent.
func ToHex(c color.NRGBA) string {
	if c.A >= 255 {
		return fmt.Sprintf("#%02x%02x%02x", c.R, c.G, c.B)
	}
	return fmt.Sprintf("#%02x%02x%02x%02x", c.R, c.G, c.B, c.A)
}

// ToHexUpper formats c as uppercase #RRGGBB or #RRGGBBAA when translucent.
func ToHexUpper(c color.NRGBA) string {
	return strings.ToUpper(ToHex(c))
}

// WithAlpha returns c with its alpha channel replaced.
func WithAlpha(c color.NRGBA, alpha uint8) color.NRGBA {
	c.A = alpha
	return c
}

// RgbToHsv converts 8-bit sRGB channels to HSV.
func RgbToHsv(r, g, b uint8) Hsv {
	red := float64(r) / 255.0
	green := float64(g) / 255.0
	blue := float64(b) / 255.0
	maxC := math.Max(red, math.Max(green, blue))
	minC := math.Min(red, math.Min(green, blue))
	delta := maxC - minC

	h := 0.0
	if delta != 0 {
		switch maxC {
		case red:
			h = math.Mod((green-blue)/delta, 6)
		case green:
			h = (blue-red)/delta + 2
		default:
			h = (red-green)/delta + 4
		}
		h *= 60
		if h < 0 {
			h += 360
		}
	}
	s := 0.0
	if maxC > 0 {
		s = delta / maxC
	}
	return Hsv{H: h, S: s, V: maxC}
}

// HsvToRgb converts HSV values to opaque color.NRGBA.
func HsvToRgb(h, s, v float64) color.NRGBA {
	hue := math.Mod(math.Mod(h, 360)+360, 360)
	c := v * s
	x := c * (1 - math.Abs(math.Mod(hue/60, 2)-1))
	m := v - c

	var red, green, blue float64
	switch {
	case hue < 60:
		red, green, blue = c, x, 0
	case hue < 120:
		red, green, blue = x, c, 0
	case hue < 180:
		red, green, blue = 0, c, x
	case hue < 240:
		red, green, blue = 0, x, c
	case hue < 300:
		red, green, blue = x, 0, c
	default:
		red, green, blue = c, 0, x
	}
	return color.NRGBA{
		R: clampByte((red + m) * 255),
		G: clampByte((green + m) * 255),
		B: clampByte((blue + m) * 255),
		A: 255,
	}
}

// Darker implements QColor::darker(factor): divides HSV value while keeping hue and saturation.
func Darker(c color.NRGBA, factor float64) color.NRGBA {
	hsv := RgbToHsv(c.R, c.G, c.B)
	out := HsvToRgb(hsv.H, hsv.S, math.Min(1, math.Max(0, hsv.V/factor)))
	out.A = c.A
	return out
}

// Lighter implements QColor::lighter(factor): multiplies HSV value and clamps to 1.
func Lighter(c color.NRGBA, factor float64) color.NRGBA {
	hsv := RgbToHsv(c.R, c.G, c.B)
	out := HsvToRgb(hsv.H, hsv.S, math.Min(1, math.Max(0, hsv.V*factor)))
	out.A = c.A
	return out
}

// Mix performs per-channel linear interpolation matching StylePrivate::mixColor.
func Mix(from, to color.NRGBA, amount float64) color.NRGBA {
	t := math.Min(1, math.Max(0, amount))
	lerp := func(a, b uint8) uint8 {
		return clampByte(float64(a) + t*(float64(b)-float64(a)))
	}
	return color.NRGBA{
		R: lerp(from.R, to.R),
		G: lerp(from.G, to.G),
		B: lerp(from.B, to.B),
		A: lerp(from.A, to.A),
	}
}

// TintedSurface mixes tint over windowBackground.
func TintedSurface(tint color.NRGBA, amount float64, windowBackground color.NRGBA) color.NRGBA {
	return Mix(windowBackground, tint, amount)
}

// PressedShade matches StylePrivate::pressedShade(): darker(fill, 1.15).
func PressedShade(fill color.NRGBA) color.NRGBA {
	if fill.A == 0 {
		return fill
	}
	return Darker(fill, 1.15)
}

func linearChannel(srgb float64) float64 {
	if srgb <= 0.03928 {
		return srgb / 12.92
	}
	return math.Pow((srgb+0.055)/1.055, 2.4)
}

// RelativeLuminance computes WCAG 2.1 relative luminance.
func RelativeLuminance(c color.NRGBA) float64 {
	return 0.2126*linearChannel(float64(c.R)/255.0) +
		0.7152*linearChannel(float64(c.G)/255.0) +
		0.0722*linearChannel(float64(c.B)/255.0)
}

// ContrastRatio computes the WCAG 2.1 contrast ratio between two colors.
func ContrastRatio(a, b color.NRGBA) float64 {
	first := RelativeLuminance(a)
	second := RelativeLuminance(b)
	high := math.Max(first, second)
	low := math.Min(first, second)
	return (high + 0.05) / (low + 0.05)
}

// ContrastTextColor chooses between textPrimary and textOnAccent; ties favour textOnAccent.
func ContrastTextColor(bg, textPrimary, textOnAccent color.NRGBA) color.NRGBA {
	if ContrastRatio(bg, textOnAccent) >= ContrastRatio(bg, textPrimary) {
		return textOnAccent
	}
	return textPrimary
}

func hueDistance(lhs, rhs float64) float64 {
	delta := math.Mod(math.Abs(lhs-rhs), 360)
	if delta > 180 {
		return 360 - delta
	}
	return delta
}

// GetTagStyle is the exact 64-bit FNV-1a + SplitMix64 port of CommonUi::getTagStyle.
func GetTagStyle(tag string, colors map[string]string) TagStyle {
	pick := func(key string, fallback color.NRGBA) color.NRGBA {
		if raw := colors[key]; raw != "" {
			if c, err := ParseColor(raw); err == nil {
				return c
			}
		}
		return fallback
	}

	windowBg := pick("window", tokens.ColorSurfaceWindow)
	green := pick("success", tokens.ColorAccentSuccess)
	accent := pick("accent", tokens.ColorAccentPrimary)
	gold := pick("warning", tokens.ColorAccentWarning)
	violet := pick("violet", tokens.ColorAccentViolet)
	teal := pick("teal", tokens.ColorAccentTeal)
	rose := pick("rose", tokens.ColorAccentRose)
	cyan := pick("cyan", tokens.ColorAccentInfo)
	orange := pick("orange", tokens.ColorAccentOrange)

	type accentEntry struct {
		fill, border, text color.NRGBA
		tint, hue          float64
	}
	hueOf := func(c color.NRGBA) float64 {
		return RgbToHsv(c.R, c.G, c.B).H
	}

	accents := []accentEntry{
		{green, green, pick("success-hover", tokens.ColorAccentSuccessHover), 0.32, hueOf(green)},
		{accent, accent, pick("accent-text", tokens.ColorTextAccent), 0.35, hueOf(accent)},
		{gold, pick("warning-border", tokens.ColorBorderWarning), gold, 0.30, hueOf(gold)},
		{violet, violet, Lighter(violet, 1.12), 0.35, hueOf(violet)},
		{teal, teal, cyan, 0.32, hueOf(teal)},
		{rose, rose, Lighter(rose, 1.12), 0.32, hueOf(rose)},
		{cyan, cyan, Lighter(cyan, 1.08), 0.32, hueOf(cyan)},
		{orange, orange, Lighter(orange, 1.08), 0.30, hueOf(orange)},
	}

	keyBytes := []byte(strings.ToUpper(strings.TrimSpace(tag)))
	var hash uint64 = 14695981039346656037
	for _, b := range keyBytes {
		hash = (hash ^ uint64(b)) * 1099511628211
	}
	hash += 0x9e3779b97f4a7c15
	hash = (hash ^ (hash >> 30)) * 0xbf58476d1ce4e5b9
	hash = (hash ^ (hash >> 27)) * 0x94d049bb133111eb
	hash ^= hash >> 31

	const tagHueCount = 8
	const tagTints = 2
	slot := hash % (tagHueCount * tagTints)
	slotHue := float64(slot%tagHueCount) * (360.0 / tagHueCount)
	lighterShade := slot >= tagHueCount

	nearest := accents[0]
	for _, entry := range accents[1:] {
		if hueDistance(slotHue, entry.hue) < hueDistance(slotHue, nearest.hue) {
			nearest = entry
		}
	}

	hsv := RgbToHsv(nearest.fill.R, nearest.fill.G, nearest.fill.B)
	satByte := math.Round(hsv.S*255) / 255
	valByte := math.Round(hsv.V*255) / 255
	slotColor := HsvToRgb(slotHue, satByte, valByte)
	tint := nearest.tint
	ink := nearest.text
	if lighterShade {
		tint += 0.16
		ink = Lighter(nearest.text, 1.15)
	}

	return TagStyle{
		Bg:     TintedSurface(slotColor, tint, windowBg),
		Border: nearest.border,
		Text:   ink,
	}
}

// ScoreFill resolves the badge fill color for a 0..10 rating using design tokens.
func ScoreFill(score float64, customStops map[string]string, elevated color.NRGBA) color.NRGBA {
	if score <= 0 {
		return elevated
	}
	if len(customStops) > 0 {
		type stop struct {
			threshold float64
			col       color.NRGBA
		}
		var stops []stop
		for k, v := range customStops {
			th, err1 := strconv.ParseFloat(k, 64)
			c, err2 := ParseColor(v)
			if err1 == nil && err2 == nil {
				stops = append(stops, stop{threshold: th, col: c})
			}
		}
		if len(stops) > 0 {
			sort.Slice(stops, func(i, j int) bool { return stops[i].threshold < stops[j].threshold })
			chosen := stops[0].col
			for _, st := range stops {
				if score >= st.threshold {
					chosen = st.col
				} else {
					break
				}
			}
			return chosen
		}
	}
	switch {
	case score < tokens.BadgeScoreThresholdMid:
		return tokens.ColorAccentDanger
	case score < tokens.BadgeScoreThresholdHigh:
		return tokens.ColorAccentOrange
	case score < tokens.BadgeScoreThresholdExcellent:
		return tokens.ColorScoreHigh
	case score < tokens.BadgeScoreThresholdExceptional:
		return tokens.ColorScoreExcellent
	default:
		return tokens.ColorScoreExceptional
	}
}

// ScoreInk chooses readable ink for a score pill.
func ScoreInk(score float64, customStops map[string]string) color.NRGBA {
	if score >= tokens.BadgeScoreThresholdExcellent {
		return tokens.ColorScoreExcellentInk
	}
	fill := ScoreFill(score, customStops, tokens.ColorSurfaceElevated)
	return ContrastTextColor(fill, tokens.ColorTextPrimary, tokens.ColorTextOnAccent)
}

// FormatScore formats a rating as "7.3 / 10.0".
func FormatScore(score float64) string {
	return fmt.Sprintf("%.1f / 10.0", math.Round(score*10)/10)
}
