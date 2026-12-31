// Reusable custom-painted and composed CommonUI controls for FluidUI.
// Every metric and default color reads from generated internal/tokens.
package ui

import (
	"fmt"
	"image/color"
	"math"
	"strings"

	"github.com/actions-bot-builder/dotfiles/style-debugger-wails-fluidui/internal/theme"
	"github.com/actions-bot-builder/dotfiles/style-debugger-wails-fluidui/internal/tokens"
	"github.com/wailsapp/wails/v3/pkg/fluidui"
)

// groupBox wraps children inside a CommonUI QGroupBox-styled panel with a
// title heading and subtle hairline frame matching group-box/frame.
func groupBox(title string, children ...fluidui.Element) fluidui.Element {
	header := fluidui.NewText(title, fluidui.TextProps{
		Size:     tokens.FontSizeSm,
		Weight:   tokens.FontWeightSemibold,
		Truncate: true,
	})
	content := fluidui.NewFlex(fluidui.FlexStyle{
		Direction: fluidui.Column,
		Gap:       tokens.Space8,
		Padding:   fluidui.AllEdges(tokens.Space12),
	}, append([]fluidui.Element{header}, children...)...)
	content.Widget.Paint = func(r *fluidui.Renderer, b fluidui.Rect) {
		r.Fill(b, tokens.RadiusBase, r.Theme.Card)
		r.Border(b, tokens.RadiusBase, tokens.GeometryBorderWidth, tokens.ColorBorderArtwork)
	}
	return content
}

func scrollPage(id string, content fluidui.Element) fluidui.Element {
	return fluidui.ScrollArea(content.Fluid()).ID(id).WithFlex(fluidui.FlexStyle{
		Width:     fluidui.Percent(100),
		Grow:      1,
		MinWidth:  fluidui.Px(0),
		MinHeight: fluidui.Px(0),
	})
}

// sectionLabel draws an accent-colored compact section heading.
func sectionLabel(text string) fluidui.Element {
	return fluidui.Text(text).FontSize(tokens.FontSizeXs).Weight(tokens.FontWeightBold)
}

// captionText draws muted secondary copy at the xs type step.
func captionText(text string) fluidui.Element {
	return fluidui.Text(text).FontSize(tokens.FontSizeXs).Muted().Truncate()
}

// scoreBadge paints a CommonUI ScoreBadge driven by a live score Ref.
func scoreBadge(scoreRef fluidui.Ref[float64], label string, cfgRef fluidui.Ref[theme.Config]) fluidui.Element {
	if label == "" {
		return fluidui.NewCustom(func(r *fluidui.Renderer, b fluidui.Rect) {
			score := scoreRef.Get()
			cfg := cfgRef.Get()
			fill := theme.ScoreFill(score, cfg.ScoreColors, tokens.ColorSurfaceElevated)
			ink := theme.ScoreInk(score, cfg.ScoreColors)
			r.Fill(b, tokens.BadgeRadius, fill)
			r.Text(b, fmt.Sprintf("%.1f", score), tokens.FontSizeXs, tokens.FontWeightBold, ink, false)
		}).WithFlex(fluidui.FlexStyle{
			Width:    fluidui.Px(34),
			Height:   fluidui.Px(18),
			NoShrink: true,
		})
	}

	text := fluidui.NewText(label, fluidui.TextProps{
		Size:   tokens.FontSizeXs,
		Weight: tokens.FontWeightBold,
	})
	text.Widget.PaintControl = func(r *fluidui.Renderer, w *fluidui.Widget, _ fluidui.ControlState) bool {
		score := scoreRef.Get()
		ink := theme.ScoreInk(score, cfgRef.Get().ScoreColors)
		r.Text(w.Bounds, w.Text, tokens.FontSizeXs, tokens.FontWeightBold, ink, false)
		return true
	}
	badge := fluidui.FlexRow(text).Align(fluidui.AlignCenter)
	badge.Widget.Flex.Padding = fluidui.Edges{Left: tokens.BadgeScorePaddingX, Right: tokens.BadgeScorePaddingX}
	badge.Widget.Flex.Height = fluidui.Px(18)
	badge.Widget.Flex.MinWidth = fluidui.Px(34)
	badge.Widget.Flex.NoShrink = true
	badge.Widget.Paint = func(r *fluidui.Renderer, b fluidui.Rect) {
		score := scoreRef.Get()
		fill := theme.ScoreFill(score, cfgRef.Get().ScoreColors, tokens.ColorSurfaceElevated)
		r.Fill(b, tokens.BadgeRadius, fill)
	}
	return badge
}

// staticScoreBadge builds a ScoreBadge for a fixed rating value.
func staticScoreBadge(score float64, label string, cfgRef fluidui.Ref[theme.Config]) fluidui.Element {
	return scoreBadge(fluidui.NewProperty(score), label, cfgRef)
}

// tagBadge paints a deterministic FNV-1a + SplitMix64 TagBadge chip.
func tagBadge(tag string, cfgRef fluidui.Ref[theme.Config]) fluidui.Element {
	w := math.Max(44, float64(len(tag))*6.8+tokens.BadgeTagPaddingX*2)
	return fluidui.NewCustom(func(r *fluidui.Renderer, b fluidui.Rect) {
		style := theme.GetTagStyle(tag, cfgRef.Get().Colors)
		r.Fill(b, tokens.BadgeTagRadius, style.Bg)
		r.Border(b, tokens.BadgeTagRadius, tokens.GeometryBorderWidth, style.Border)
		r.Text(
			fluidui.Rect{X: b.X + tokens.BadgeTagPaddingX, Y: b.Y, W: b.W - tokens.BadgeTagPaddingX*2, H: b.H},
			tag,
			tokens.FontSizeXs,
			tokens.FontWeightBold,
			style.Text,
			false,
		)
	}).WithFlex(fluidui.FlexStyle{
		Width:    fluidui.Px(w),
		Height:   fluidui.Px(tokens.ButtonHeightCompact),
		NoShrink: true,
	})
}

// dynamicTagBadge renders a TagBadge following a live string Ref.
func dynamicTagBadge(tagRef fluidui.Ref[string], cfgRef fluidui.Ref[theme.Config]) fluidui.Element {
	return fluidui.NewCustom(func(r *fluidui.Renderer, b fluidui.Rect) {
		tag := strings.TrimSpace(tagRef.Get())
		if tag == "" {
			return
		}
		style := theme.GetTagStyle(tag, cfgRef.Get().Colors)
		r.Fill(b, tokens.BadgeTagRadius, style.Bg)
		r.Border(b, tokens.BadgeTagRadius, tokens.GeometryBorderWidth, style.Border)
		r.Text(
			fluidui.Rect{X: b.X + tokens.BadgeTagPaddingX, Y: b.Y, W: b.W - tokens.BadgeTagPaddingX*2, H: b.H},
			tag,
			tokens.FontSizeXs,
			tokens.FontWeightBold,
			style.Text,
			false,
		)
	}).WithFlex(fluidui.FlexStyle{
		Width:    fluidui.Px(120),
		Height:   fluidui.Px(tokens.ButtonHeightCompact),
		NoShrink: true,
	})
}

// pillBadge renders a compact status badge (neutral, success, warning, danger).
func pillBadge(label string, variant string) fluidui.Element {
	w := math.Max(34, float64(len(label))*7.2+tokens.Space8*2)
	return fluidui.NewCustom(func(r *fluidui.Renderer, b fluidui.Rect) {
		fill := tokens.ColorSurfaceRaised
		ink := tokens.ColorTextPrimary
		switch variant {
		case "success":
			fill = tokens.ColorAccentSuccess
			ink = theme.ContrastTextColor(fill, tokens.ColorTextPrimary, tokens.ColorTextOnAccent)
		case "warning":
			fill = tokens.ColorAccentWarning
			ink = theme.ContrastTextColor(fill, tokens.ColorTextPrimary, tokens.ColorTextOnAccent)
		case "danger":
			fill = tokens.ColorAccentDanger
			ink = theme.ContrastTextColor(fill, tokens.ColorTextPrimary, tokens.ColorTextOnAccent)
		}
		r.Fill(b, tokens.BadgeRadius, fill)
		r.Text(
			fluidui.Rect{X: b.X + tokens.Space6, Y: b.Y, W: b.W - tokens.Space12, H: b.H},
			strings.ToUpper(label),
			tokens.FontSizeXs,
			tokens.FontWeightSemibold,
			ink,
			false,
		)
	}).WithFlex(fluidui.FlexStyle{
		Width:    fluidui.Px(w),
		Height:   fluidui.Px(22),
		NoShrink: true,
	})
}

// meterBar paints the rounded pill MeterBar with a vertical lighter(fill, 1.12) gradient.
func meterBar(valueRef fluidui.Ref[float64], maxVal float64, caption string, fill color.NRGBA) fluidui.Element {
	bar := fluidui.NewCustom(func(r *fluidui.Renderer, b fluidui.Rect) {
		frac := 0.0
		if maxVal > 0 {
			frac = math.Min(1, math.Max(0, valueRef.Get()/maxVal))
		}
		rad := tokens.MeterHeight / 2
		trackRect := fluidui.Rect{X: b.X, Y: b.Y, W: b.W, H: tokens.MeterHeight}
		r.Fill(trackRect, rad, tokens.MeterTrackColor)
		if frac > 0 {
			top := theme.Lighter(fill, 1.12)
			chunkW := math.Max(tokens.MeterHeight, b.W*frac)
			chunkRect := fluidui.Rect{X: b.X, Y: b.Y, W: math.Min(b.W, chunkW), H: tokens.MeterHeight}
			r.FillVerticalGradient(chunkRect, rad, top, fill)
		}
	}).WithFlex(fluidui.FlexStyle{
		Width:    fluidui.Percent(100),
		Height:   fluidui.Px(tokens.MeterHeight),
		NoShrink: true,
	})
	if caption == "" {
		return bar
	}
	return fluidui.FlexColumn(
		fluidui.Text(caption).FontSize(tokens.FontSizeXs).Muted(),
		bar,
	).Gap(tokens.MeterCaptionGap)
}

// dialWidget paints QDial's 41-notch face using generated component.dial.* tokens.
func dialWidget(valueRef fluidui.Ref[float64], minVal, maxVal float64) fluidui.Element {
	size := tokens.DialControlSize
	centre := size / 2
	notchCount := tokens.DialNotchCount
	notchInner := tokens.DialNotchInnerRadius
	notchOuter := notchInner + tokens.DialNotchLength
	bodyRadius := tokens.DialBodyRadius
	pointerLen := tokens.DialPointerLength

	angleOf := func(share float64) float64 {
		return ((135 - share*270) * math.Pi) / 180
	}
	point := func(cx, cy, angle, radius float64) [2]float64 {
		return [2]float64{cx + math.Sin(angle)*radius, cy - math.Cos(angle)*radius}
	}

	return fluidui.NewCustom(func(r *fluidui.Renderer, b fluidui.Rect) {
		cx := b.X + centre
		cy := b.Y + centre
		for i := range notchCount {
			angle := angleOf(float64(i) / float64(notchCount-1))
			p0 := point(cx, cy, angle, notchInner)
			p1 := point(cx, cy, angle, notchOuter)
			r.Stroke([][2]float64{p0, p1}, tokens.DialNotchWidth, tokens.DialNotchColor)
		}
		bodyRect := fluidui.Rect{
			X: cx - bodyRadius,
			Y: cy - bodyRadius,
			W: bodyRadius * 2,
			H: bodyRadius * 2,
		}
		r.Fill(bodyRect, bodyRadius, tokens.DialBodyColor)
		r.Border(bodyRect, bodyRadius, 1.2, tokens.DialBodyBorder)

		frac := 0.0
		if maxVal > minVal {
			frac = math.Min(1, math.Max(0, (valueRef.Get()-minVal)/(maxVal-minVal)))
		}
		ang := angleOf(frac)
		left := point(cx, cy, ang-0.12, pointerLen)
		right := point(cx, cy, ang+0.12, pointerLen)
		r.Polygon([][2]float64{{cx, cy}, left, right}, tokens.DialPointerColor)
	}).WithFlex(fluidui.FlexStyle{
		Width:    fluidui.Px(size),
		Height:   fluidui.Px(size),
		NoShrink: true,
	})
}

var lcdSegments = map[rune]string{
	'0': "abcdef",
	'1': "bc",
	'2': "abged",
	'3': "abgcd",
	'4': "fgbc",
	'5': "afgcd",
	'6': "afgecd",
	'7': "abc",
	'8': "abcdefg",
	'9': "abcdfg",
	'-': "g",
}

// lcdNumber paints QLCDNumber's flat 7-segment display using generated component.lcd.* tokens.
func lcdNumber(valueRef fluidui.Ref[float64]) fluidui.Element {
	return fluidui.NewCustom(func(r *fluidui.Renderer, b fluidui.Rect) {
		r.Fill(b, tokens.RadiusXs, tokens.LcdBackground)
		text := fmt.Sprintf("%.0f", math.Round(valueRef.Get()))
		dw := tokens.LcdDigitWidth
		dh := tokens.LcdDigitHeight
		gap := tokens.LcdDigitGap
		totalW := float64(len(text))*dw + float64(max(0, len(text)-1))*gap
		startX := b.X + b.W - tokens.LcdPaddingInline - totalW
		startY := b.Y + (b.H-dh)/2

		for i, ch := range text {
			x := startX + float64(i)*(dw+gap)
			y := startY
			segs := lcdSegments[ch]
			for _, seg := range segs {
				var pts [][2]float64
				switch seg {
				case 'a':
					pts = [][2]float64{{x + 1, y}, {x + dw - 1, y}}
				case 'b':
					pts = [][2]float64{{x + dw, y + 1}, {x + dw, y + dh/2 - 0.5}}
				case 'c':
					pts = [][2]float64{{x + dw, y + dh/2 + 0.5}, {x + dw, y + dh - 1}}
				case 'd':
					pts = [][2]float64{{x + 1, y + dh}, {x + dw - 1, y + dh}}
				case 'e':
					pts = [][2]float64{{x, y + dh/2 + 0.5}, {x, y + dh - 1}}
				case 'f':
					pts = [][2]float64{{x, y + 1}, {x, y + dh/2 - 0.5}}
				case 'g':
					pts = [][2]float64{{x + 1, y + dh/2}, {x + dw - 1, y + dh/2}}
				}
				r.Stroke(pts, tokens.LcdSegmentThickness, tokens.LcdForeground)
			}
		}
	}).WithFlex(fluidui.FlexStyle{
		Width:    fluidui.Px(math.Max(tokens.LcdMinWidth, 64)),
		Height:   fluidui.Px(tokens.LcdHeight),
		NoShrink: true,
	})
}

// commandLinkCard paints QCommandLinkButton's full-width flat panel.
func commandLinkCard(title, description string, onClick func()) fluidui.Element {
	btn := fluidui.NewButton(title, fluidui.ButtonProps{
		Variant: fluidui.Secondary,
		OnClick: onClick,
	}).WithFlex(fluidui.FlexStyle{
		Width:    fluidui.Percent(100),
		Height:   fluidui.Px(34),
		NoShrink: true,
	})
	return fluidui.FlexColumn(
		btn,
		captionText(description),
	).Gap(tokens.Space4)
}

// toastCard paints a CommonUI InAppToast with its 4px leading severity stripe.
func toastCard(heading, body, severity string) fluidui.Element {
	accent := tokens.ColorAccentInfo
	glyph := ""
	switch severity {
	case "success":
		accent = tokens.ColorAccentSuccess
		glyph = "✓ "
	case "warning":
		accent = tokens.ColorAccentWarning
		glyph = "⚠ "
	case "error":
		accent = tokens.ColorAccentDanger
		glyph = "✕ "
	}
	card := fluidui.FlexColumn(
		fluidui.NewText(glyph+heading, fluidui.TextProps{
			Size:   tokens.FontSizeBase,
			Weight: tokens.FontWeightSemibold,
		}),
		captionText(body),
	).Gap(tokens.Space2)
	card.Widget.Flex = &fluidui.FlexStyle{
		Direction: fluidui.Column,
		Gap:       tokens.Space2,
		Padding: fluidui.Edges{
			Top:    tokens.Space8,
			Right:  tokens.PopoverPaddingX,
			Bottom: tokens.Space8,
			Left:   tokens.PopoverPaddingX + tokens.PopoverToastAccentWidth,
		},
		Width:     fluidui.Percent(100),
		MinHeight: fluidui.Px(tokens.PopoverToastMinHeight),
	}
	card.Widget.Paint = func(r *fluidui.Renderer, b fluidui.Rect) {
		r.Fill(b, tokens.PopoverToastRadius, tokens.ColorSurfaceDefault)
		r.Fill(
			fluidui.Rect{X: b.X, Y: b.Y, W: tokens.PopoverToastAccentWidth, H: b.H},
			2,
			accent,
		)
	}
	return card
}

// colorSwatchBox displays a small rounded colour preview well.
func colorSwatchBox(col color.NRGBA) fluidui.Element {
	return fluidui.NewCustom(func(r *fluidui.Renderer, b fluidui.Rect) {
		r.Fill(b, tokens.RadiusXs, col)
		r.Border(b, tokens.RadiusXs, tokens.GeometryBorderWidth, tokens.ColorBorderDefault)
	}).WithFlex(fluidui.FlexStyle{
		Width:    fluidui.Px(24),
		Height:   fluidui.Px(24),
		NoShrink: true,
	})
}
