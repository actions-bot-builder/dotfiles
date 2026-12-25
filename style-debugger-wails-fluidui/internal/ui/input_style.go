package ui

import (
	"image/color"
	"math"
	"strconv"
	"strings"
	"unicode/utf8"

	"github.com/actions-bot-builder/dotfiles/style-debugger-wails-fluidui/internal/theme"
	"github.com/actions-bot-builder/dotfiles/style-debugger-wails-fluidui/internal/tokens"
	"github.com/wailsapp/wails/v3/pkg/fluidui"
)

const (
	// FluidUI v3.2.0 leaves 9 logical pixels above and below a single-line caret.
	lineEditCaretInset  = 9.0
	lineEditCaretHeight = tokens.GeometryBaseFontPx + 2
	qLineEditHeight     = lineEditCaretInset*2 + lineEditCaretHeight
)

func qLineEdit(element fluidui.Element) fluidui.Element {
	if element.Widget != nil {
		if element.Widget.Flex == nil {
			element.Widget.Flex = &fluidui.FlexStyle{}
		}
		element.Widget.Flex.Height = fluidui.Px(qLineEditHeight)
		element.Widget.Flex.MinHeight = fluidui.Px(qLineEditHeight)
		element.Widget.PaintFrame = paintLineEditFrame
	}
	return element
}

func qTextArea(element fluidui.Element) fluidui.Element {
	if element.Widget != nil {
		element.Widget.PaintFrame = paintTextAreaFrame
	}
	return element
}

func qCodeEditor(element fluidui.Element) fluidui.Element {
	if element.Widget != nil {
		element.Widget.PaintFrame = paintCodeEditorFrame
	}
	return element
}

func paintLineEditFrame(r *fluidui.Renderer, w *fluidui.Widget, state fluidui.ControlState) bool {
	bounds := w.Bounds
	r.Fill(bounds, tokens.InputRadius, lineEditFill(r, state))

	if state.Disabled {
		return true
	}
	underline := r.Theme.Border
	thickness := tokens.InputUnderlineThicknessRest
	switch {
	case state.Invalid:
		underline = r.Theme.Destructive
		if r.Theme.Dark {
			underline = tokens.ColorAccentDangerHover
		}
	case state.Focused:
		underline = r.Theme.Primary
		thickness = tokens.InputUnderlineThicknessFocused
	}
	paintRoundedUnderline(r, bounds, thickness, underline)
	return true
}

func lineEditFill(r *fluidui.Renderer, state fluidui.ControlState) color.NRGBA {
	switch {
	case state.Disabled:
		if r.Theme.Dark {
			return tokens.ColorSurfaceElevated
		}
		return theme.Mix(r.Theme.Input, r.Theme.Background, 0.4)
	case state.Invalid:
		if r.Theme.Dark {
			return theme.Mix(r.Theme.Background, tokens.ColorSurfaceError, tokens.InputErrorTintAmount)
		}
		return theme.Mix(r.Theme.Background, r.Theme.Destructive, tokens.InputErrorTintAmount)
	case state.Focused:
		return r.Theme.Input
	case state.Hovered:
		if r.Theme.Dark {
			return tokens.ColorSurfaceInputHover
		}
		return theme.Mix(r.Theme.Input, r.Theme.Card, 0.12)
	default:
		if r.Theme.Dark {
			return tokens.ColorSurfaceInputIdle
		}
		return r.Theme.Input
	}
}

func paintRoundedUnderline(r *fluidui.Renderer, bounds fluidui.Rect, thickness float64, fill color.NRGBA) {
	left := bounds.X + 1
	right := bounds.X + bounds.W - 1
	radius := min(tokens.InputUnderlineRadius, (right-left)/2)
	if radius <= 0 || thickness <= 0 {
		return
	}
	bottom := bounds.Y + bounds.H - thickness/2
	var points [10][2]float64
	count := 0
	for i := 0; i <= 4; i++ {
		angle := math.Pi + float64(i)*math.Pi/8
		points[count] = [2]float64{
			left + radius + radius*math.Cos(angle),
			bottom - radius - radius*math.Sin(angle),
		}
		count++
	}
	for i := 0; i <= 4; i++ {
		angle := 1.5*math.Pi + float64(i)*math.Pi/8
		points[count] = [2]float64{
			right - radius + radius*math.Cos(angle),
			bottom - radius - radius*math.Sin(angle),
		}
		count++
	}
	r.Stroke(points[:count], thickness, fill)
}

func paintTextAreaFrame(r *fluidui.Renderer, w *fluidui.Widget, state fluidui.ControlState) bool {
	bounds := w.Bounds
	fill := r.Theme.Input
	border := r.Theme.Border
	switch {
	case state.Disabled:
		fill = theme.Mix(fill, r.Theme.Background, 0.35)
	case state.Invalid:
		fill = theme.Mix(fill, r.Theme.Destructive, 0.1)
		border = r.Theme.Destructive
	case state.Focused:
		border = r.Theme.Primary
	case state.Hovered:
		fill = theme.Mix(fill, r.Theme.Card, 0.16)
	}
	r.Fill(bounds, tokens.RadiusBase, fill)
	r.Border(bounds, tokens.RadiusBase, tokens.GeometryBorderWidth, border)
	return true
}

func paintCodeEditorFrame(r *fluidui.Renderer, w *fluidui.Widget, state fluidui.ControlState) bool {
	border := r.Theme.Border
	if state.Disabled {
		border = theme.Mix(border, r.Theme.Background, 0.5)
	} else if state.Invalid {
		border = r.Theme.Destructive
	} else if state.Focused {
		border = r.Theme.Primary
	}
	r.Fill(w.Bounds, tokens.RadiusBase, r.Theme.Input)
	r.Border(w.Bounds, tokens.RadiusBase, tokens.GeometryBorderWidth, border)
	return true
}

func paintCodeWhitespaceMarkers(r *fluidui.Renderer, w *fluidui.Widget, selectionStart, selectionEnd int) {
	if w == nil || w.Text == "" || w.Bounds.W <= 0 || w.Bounds.H <= 18 {
		return
	}

	size := w.Size
	if size <= 0 {
		size = tokens.GeometryCodeFontPx
	}
	scale := r.TextScale()
	lineHeight := size * 1.5 * scale
	if lineHeight <= 0 {
		return
	}

	lineCount := strings.Count(w.Text, "\n") + 1
	textX := w.Bounds.X + 13
	if w.LineNumbers {
		digits := len(strconv.Itoa(strings.Count(w.Text, "\n") + max(w.LineNumberStart, 1)))
		textX += max(28.0, float64(digits)*size*scale*0.7+16)
	}
	textY := w.Bounds.Y + lineEditCaretInset
	visibleLines := min(lineCount, int(math.Ceil((w.Bounds.H-2*lineEditCaretInset)/lineHeight)))
	textRight := w.Bounds.X + w.Bounds.W - 13
	marker := r.Theme.MutedForeground
	marker = theme.WithAlpha(marker, min(marker.A, uint8(170)))

	r.WithFontFamily(fluidui.MonospaceFont, func() {
		spaceAdvance, _ := r.Measure(" ", size, 400)
		lineStart := 0
		runeOffset := 0
		for row := 0; row < visibleLines && lineStart <= len(w.Text); row++ {
			lineEnd := len(w.Text)
			if newline := strings.IndexByte(w.Text[lineStart:], '\n'); newline >= 0 {
				lineEnd = lineStart + newline
			}
			line := w.Text[lineStart:lineEnd]
			centerY := textY + (float64(row)+0.5)*lineHeight
			x := textX
			for offset, ch := range line {
				advance := spaceAdvance
				if ch >= utf8.RuneSelf {
					advance, _ = r.Measure(string(ch), size, 400)
				}
				if ch == '\t' {
					before, _ := r.Measure(line[:offset], size, 400)
					after, _ := r.Measure(line[:offset+1], size, 400)
					advance = max(0.0, after-before)
					if advance < 1 {
						advance = max(spaceAdvance, size*0.6)
					}
				}
				if x+advance > textRight {
					break
				}

				switch ch {
				case ' ':
					r.Fill(fluidui.Rect{
						X: x + advance/2 - 1.1,
						Y: centerY - 1.1,
						W: 2.2,
						H: 2.2,
					}, 1.1, marker)
				case '\t':
					start, end := x+2, x+advance-2
					selected := runeOffset < selectionEnd && runeOffset+1 > selectionStart
					if !selected {
						r.Fill(fluidui.Rect{
							X: x,
							Y: centerY - lineHeight/2,
							W: advance,
							H: lineHeight,
						}, 0, r.Theme.Input)
					}
					if end-start < 3 {
						start, end = x+0.5, x+advance-0.5
					}
					head := min(3.0, max(1.0, (end-start)/3))
					rise := min(2.0, max(1.0, (end-start)/4))
					r.Stroke([][2]float64{{start, centerY}, {end, centerY}}, 1, marker)
					r.Stroke([][2]float64{{end, centerY}, {end - head, centerY - rise}}, 1, marker)
					r.Stroke([][2]float64{{end, centerY}, {end - head, centerY + rise}}, 1, marker)
				}
				x += advance
				runeOffset++
			}
			if lineEnd < len(w.Text) {
				runeOffset++
			}
			lineStart = lineEnd + 1
		}
	})
}
