//go:build cgo

package ui

import (
	"image/color"
	"math"
	"testing"

	"github.com/actions-bot-builder/dotfiles/style-debugger-wails-fluidui/internal/theme"
	"github.com/actions-bot-builder/dotfiles/style-debugger-wails-fluidui/internal/tokens"
	"github.com/wailsapp/wails/v3/pkg/fluidui"
)

func TestLineEditFrameUsesTokenStatesAndRoundedUnderlinesOffscreen(t *testing.T) {
	palette := theme.ToFluidUITheme(theme.DefaultConfig(), true)
	renderer, err := fluidui.NewRenderer(120, 50, 1, palette)
	if err != nil {
		t.Fatal(err)
	}
	defer renderer.Close()

	element := qLineEdit(fluidui.NewInput(fluidui.InputProps{}))
	if element.Widget.PaintFrame == nil {
		t.Fatal("QLineEdit frame painter was not installed")
	}
	widget := &fluidui.Widget{Bounds: fluidui.Rect{X: 4, Y: 4, W: 100, H: 30}}
	for _, test := range []struct {
		name       string
		state      fluidui.ControlState
		wantFill   color.NRGBA
		wantAccent color.NRGBA
	}{
		{"idle", fluidui.ControlState{}, tokens.ColorSurfaceInputIdle, palette.Border},
		{"hovered", fluidui.ControlState{State: fluidui.State{Hovered: true}}, tokens.ColorSurfaceInputHover, palette.Border},
		{"focused", fluidui.ControlState{State: fluidui.State{Focused: true}}, palette.Input, palette.Primary},
		{"invalid", fluidui.ControlState{State: fluidui.State{Invalid: true}},
			theme.Mix(palette.Background, tokens.ColorSurfaceError, tokens.InputErrorTintAmount), tokens.ColorAccentDangerHover},
		{"disabled", fluidui.ControlState{State: fluidui.State{Disabled: true}}, tokens.ColorSurfaceElevated, tokens.ColorSurfaceElevated},
	} {
		t.Run(test.name, func(t *testing.T) {
			renderer.Clear()
			if !element.Widget.PaintFrame(renderer, widget, test.state) {
				t.Fatal("custom frame did not replace the default input frame")
			}
			image := renderer.Image()
			fill := color.NRGBAModel.Convert(image.At(50, 20)).(color.NRGBA)
			if fill != test.wantFill {
				t.Fatalf("input fill = %+v, want token color %+v", fill, test.wantFill)
			}
			accent := color.NRGBAModel.Convert(image.At(50, 33)).(color.NRGBA)
			if accent != test.wantAccent {
				t.Fatalf("underline pixel = %+v, want %+v", accent, test.wantAccent)
			}
			if test.name == "idle" {
				background := color.NRGBAModel.Convert(image.At(1, 1)).(color.NRGBA)
				corner := color.NRGBAModel.Convert(image.At(4, 4)).(color.NRGBA)
				if corner != background {
					t.Fatalf("input corner = %+v, want unfilled background %+v", corner, background)
				}
				underlineEnd := color.NRGBAModel.Convert(image.At(5, 33)).(color.NRGBA)
				roundedSegment := color.NRGBAModel.Convert(image.At(7, 33)).(color.NRGBA)
				distance := func(a, b color.NRGBA) int {
					return int(math.Abs(float64(int(a.R)-int(b.R)))) +
						int(math.Abs(float64(int(a.G)-int(b.G)))) +
						int(math.Abs(float64(int(a.B)-int(b.B))))
				}
				if distance(underlineEnd, test.wantFill) >= distance(roundedSegment, test.wantFill) {
					t.Fatalf("underline endpoint is not rounded: outer %+v, inner %+v, fill %+v",
						underlineEnd, roundedSegment, test.wantFill)
				}
			}
		})
	}
}

func TestCodeEditorWhitespaceMarkersPaintOverTextOffscreen(t *testing.T) {
	palette := theme.ToFluidUITheme(theme.DefaultConfig(), true)
	renderer, err := fluidui.NewRenderer(240, 100, 4, palette)
	if err != nil {
		t.Fatal(err)
	}
	defer renderer.Close()

	text := "x y\tz"
	editor := qCodeEditor(fluidui.NewTextarea(fluidui.TextareaProps{
		Value: text,
	})).ID("test-editor").WithFontFamily(fluidui.MonospaceFont).FontSize(tokens.GeometryCodeFontPx).
		WithFlex(fluidui.FlexStyle{Width: fluidui.Percent(100), Height: fluidui.Px(80)})
	overlay := fluidui.NewCustom(func(r *fluidui.Renderer, bounds fluidui.Rect) {
		paintCodeWhitespaceMarkers(r, &fluidui.Widget{
			Bounds: bounds,
			Text:   text,
			Size:   tokens.GeometryCodeFontPx,
		}, 0, 0)
	}).Order(1).Absolute(fluidui.Px(0), fluidui.Px(0), fluidui.Px(0), fluidui.Px(0))
	if overlay.Widget != nil {
		overlay.Widget.Inert = true
	}
	root := fluidui.FlexColumn(editor, overlay).WithFlex(fluidui.FlexStyle{
		Width:  fluidui.Px(240),
		Height: fluidui.Px(100),
	})
	appUI := fluidui.NewUI()
	appUI.SetRendererMeasurer(renderer)
	if err := appUI.AddTree(root); err != nil {
		t.Fatal(err)
	}
	if err := appUI.Layout(fluidui.Rect{W: 240, H: 100}); err != nil {
		t.Fatal(err)
	}
	renderer.Clear()
	appUI.Draw(renderer)
	bounds, ok := appUI.Bounds("test-editor")
	if !ok {
		t.Fatal("missing editor bounds")
	}

	var prefixWidth, tabWidth float64
	renderer.WithFontFamily(fluidui.MonospaceFont, func() {
		prefixWidth, _ = renderer.Measure("x y", tokens.GeometryCodeFontPx, 400)
		afterTab, _ := renderer.Measure("x y\t", tokens.GeometryCodeFontPx, 400)
		tabWidth = afterTab - prefixWidth
	})
	tabStart := bounds.X + 13 + prefixWidth
	centerX := tabStart + tabWidth/2
	centerY := bounds.Y + 9 + tokens.GeometryCodeFontPx*1.5/2
	image := renderer.Image()
	pixel := func(x, y float64) color.NRGBA {
		return color.NRGBAModel.Convert(image.At(int(math.Round(x*4)), int(math.Round(y*4)))).(color.NRGBA)
	}
	background := pixel(bounds.X+5, centerY)
	arrow := pixel(centerX, centerY)
	if arrow == background {
		t.Fatal("tab arrow shaft was not painted over the textarea text")
	}
	erasedGlyph := pixel(tabStart+1, centerY-5)
	if erasedGlyph != background {
		t.Fatalf("tab glyph remained visible beneath marker: %+v, background %+v", erasedGlyph, background)
	}
	spaceX := bounds.X + 13 + prefixWidth/2
	spaceDot := pixel(spaceX, centerY)
	if spaceDot == background {
		t.Fatal("space marker dot was not painted")
	}
}

func TestScoreBadgeUsesMeasuredTextWidthOffscreen(t *testing.T) {
	palette := theme.ToFluidUITheme(theme.DefaultConfig(), true)
	renderer, err := fluidui.NewRenderer(640, 80, 1, palette)
	if err != nil {
		t.Fatal(err)
	}
	defer renderer.Close()

	labels := []string{"IMDB: 8.7 (1M)", "ANILIST: 8.2 S2 (4K)", "评分：9.2 🎬"}
	elements := make([]fluidui.Element, 0, len(labels))
	for i, label := range labels {
		elements = append(elements, staticScoreBadge(8.7, label, fluidui.NewProperty(theme.DefaultConfig())).ID(
			[]string{"score-imdb", "score-anilist", "score-unicode"}[i],
		))
	}
	root := fluidui.FlexRow(elements...).WithFlex(fluidui.FlexStyle{
		Width:  fluidui.Px(620),
		Height: fluidui.Px(40),
	})
	appUI := fluidui.NewUI()
	appUI.SetRendererMeasurer(renderer)
	if err := appUI.AddTree(root); err != nil {
		t.Fatal(err)
	}
	if err := appUI.Layout(fluidui.Rect{W: 640, H: 80}); err != nil {
		t.Fatal(err)
	}

	for i, label := range labels {
		bounds, ok := appUI.Bounds([]string{"score-imdb", "score-anilist", "score-unicode"}[i])
		if !ok {
			t.Fatalf("missing bounds for %q", label)
		}
		textWidth, _ := renderer.Measure(label, tokens.FontSizeXs, tokens.FontWeightBold)
		want := math.Max(34, textWidth+tokens.BadgeScorePaddingX*2)
		if math.Abs(bounds.W-want) > 1 {
			t.Errorf("%q badge width = %.2f; measured text plus padding = %.2f", label, bounds.W, want)
		}
	}
}
