package ui

import (
	"fmt"

	"github.com/actions-bot-builder/dotfiles/style-debugger-wails-fluidui/internal/theme"
	"github.com/actions-bot-builder/dotfiles/style-debugger-wails-fluidui/internal/tokens"
	"github.com/wailsapp/wails/v3/pkg/fluidui"
)

func (sh *Shell) buildThemeContrastPage() fluidui.Element {
	cfgRef := sh.state.ThemeConfig
	scoreRef := sh.state.Score
	tagRef := fluidui.NewProperty("ambient")

	scoreLabel := fluidui.NewProperty(theme.FormatScore(scoreRef.Get()))
	ratio := theme.ContrastRatio(tokens.ColorTextPrimary, tokens.ColorSurfaceWindow)
	aaVariant := "danger"
	aaText := "AA fails"
	if ratio >= 4.5 {
		aaVariant = "success"
		aaText = "AA"
	}
	aaaVariant := "danger"
	aaaText := "AAA fails"
	if ratio >= 7.0 {
		aaaVariant = "success"
		aaaText = "AAA"
	}

	accentDraft := cfgRef.Get().Colors["accent"]
	windowDraft := cfgRef.Get().Colors["window"]

	grid := fluidui.NewGrid(fluidui.GridStyle{
		Columns: []fluidui.GridTrack{fluidui.FractionTrack(1), fluidui.FractionTrack(1)},
	},
		groupBox("Score Preview",
			fluidui.FlexRow(
				scoreBadge(scoreRef, "", cfgRef),
				fluidui.Text("").BindText(scoreLabel).FontSize(tokens.FontSizeBase),
			).Gap(tokens.Space8).Align(fluidui.AlignCenter),
			fluidui.NewSlider(fluidui.SliderProps{
				Value: scoreRef.Get(),
				Min:   0,
				Max:   10,
				Step:  0.25,
				OnChange: func(v float64) {
					scoreRef.Set(v)
					scoreLabel.Set(theme.FormatScore(v))
					sh.invalidate()
				},
			}),
			captionText("Drives the badge fill, ink, and formatted label live."),
		),
		groupBox("Contrast Calculator",
			fluidui.NewCustom(func(r *fluidui.Renderer, b fluidui.Rect) {
				r.Fill(b, tokens.RadiusBase, tokens.ColorSurfaceWindow)
				r.Border(b, tokens.RadiusBase, tokens.GeometryBorderWidth, tokens.ColorBorderDefault)
				r.Text(fluidui.Rect{X: b.X + 12, Y: b.Y + 10, W: b.W - 24, H: 20}, "Sample text", tokens.FontSizeTitle, tokens.FontWeightBold, tokens.ColorTextPrimary, false)
				r.Text(fluidui.Rect{X: b.X + 12, Y: b.Y + 34, W: b.W - 24, H: 20}, "The quick brown fox jumps over the lazy dog.", tokens.FontSizeBase, tokens.FontWeightNormal, tokens.ColorTextPrimary, false)
			}).WithFlex(fluidui.FlexStyle{Width: fluidui.Percent(100), Height: fluidui.Px(64)}),
			fluidui.FlexRow(
				fluidui.NewText(fmt.Sprintf("%.2f:1", ratio), fluidui.TextProps{Size: tokens.FontSizeTitle, Weight: tokens.FontWeightBold}),
				pillBadge(aaText, aaVariant),
				pillBadge(aaaText, aaaVariant),
				captionText("WCAG 2.1 body text: AA 4.5:1, AAA 7:1."),
			).Gap(tokens.Space6).Align(fluidui.AlignCenter),
		),
		groupBox("Tag Preview",
			fluidui.NewInput(fluidui.InputProps{
				Value:    tagRef.Get(),
				OnChange: func(v string) { tagRef.Set(v); sh.invalidate() },
			}),
			dynamicTagBadge(tagRef, cfgRef),
			fluidui.FlexRow(
				tagBadge("ANIME", cfgRef),
				tagBadge("MOVIE", cfgRef),
				tagBadge("COMEDY", cfgRef),
				tagBadge("DRAMA", cfgRef),
				tagBadge("URGENT", cfgRef),
			).Gap(tokens.Space6),
			captionText("Exact 64-bit FNV-1a + SplitMix64 hash from Qt theme_store.cpp."),
		),
		groupBox("Live Theme Overrides",
			fluidui.FlexRow(
				captionText("Accent"),
				fluidui.NewInput(fluidui.InputProps{
					Value:    accentDraft,
					OnChange: func(v string) { accentDraft = v },
				}).Grow(1),
			).Gap(tokens.Space8).Align(fluidui.AlignCenter),
			fluidui.FlexRow(
				captionText("Window"),
				fluidui.NewInput(fluidui.InputProps{
					Value:    windowDraft,
					OnChange: func(v string) { windowDraft = v },
				}).Grow(1),
			).Gap(tokens.Space8).Align(fluidui.AlignCenter),
			fluidui.FlexRow(
				fluidui.NewButton("Apply Live", fluidui.ButtonProps{
					OnClick: func() {
						next := cfgRef.Get().Clone()
						if norm, ok := theme.ParseHexColor(accentDraft); ok {
							next.Colors["accent"] = norm
						}
						if norm, ok := theme.ParseHexColor(windowDraft); ok {
							next.Colors["window"] = norm
						}
						cfgRef.Set(next)
						sh.applyTheme()
						sh.setStatus("Live theme overrides applied")
					},
				}),
				fluidui.NewButton("Reset to Defaults", fluidui.ButtonProps{
					Variant: fluidui.Secondary,
					OnClick: func() {
						def := theme.DefaultConfig()
						accentDraft = def.Colors["accent"]
						windowDraft = def.Colors["window"]
						cfgRef.Set(def)
						sh.applyTheme()
						sh.setStatus("Reset to Kanagawa Wave defaults")
					},
				}),
			).Gap(tokens.Space6),
		),
	).Gap(tokens.Space12).Padding(tokens.Space8)

	return fluidui.ScrollArea(grid).WithFlex(fluidui.FlexStyle{Grow: 1, MinHeight: fluidui.Px(0)})
}
