package ui

import (
	"github.com/actions-bot-builder/dotfiles/style-debugger-wails-fluidui/internal/tokens"
	"github.com/wailsapp/wails/v3/pkg/fluidui"
)

func (sh *Shell) buildRatingsMetersPage() fluidui.Element {
	cfgRef := sh.state.ThemeConfig

	scoreRow := fluidui.FlexRow(
		staticScoreBadge(2.4, "2.4", cfgRef),
		staticScoreBadge(6.8, "6.8", cfgRef),
		staticScoreBadge(8.2, "8.2", cfgRef),
		staticScoreBadge(9.4, "9.4", cfgRef),
		staticScoreBadge(10.0, "10", cfgRef),
		staticScoreBadge(8.7, "IMDB: 8.7", cfgRef),
	).Gap(tokens.Space6)

	formattedRow := fluidui.FlexRow(
		staticScoreBadge(8.7, "IMDB: 8.7 (1M)", cfgRef),
		staticScoreBadge(8.2, "ANILIST: 8.2 S2 (4K)", cfgRef),
		staticScoreBadge(7.4, "ANILIST: 7.4 S? (1K)", cfgRef),
		staticScoreBadge(0, "IMDB: Loading…", cfgRef),
	).Gap(tokens.Space6)

	meters := fluidui.FlexColumn(
		meterBar(fluidui.NewProperty(0.0), 100, "0%", tokens.ColorAccentPrimary),
		meterBar(fluidui.NewProperty(35.0), 100, "35%", tokens.ColorAccentPrimary),
		meterBar(fluidui.NewProperty(100.0), 100, "100%", tokens.ColorAccentPrimary),
		meterBar(fluidui.NewProperty(82.0), 100, "Disk 82%", tokens.ColorAccentWarning),
	).Gap(tokens.Space8)

	posterCard := func(title, subtitle string) fluidui.Element {
		poster := fluidui.NewCustom(func(r *fluidui.Renderer, b fluidui.Rect) {
			r.Fill(b, tokens.RadiusBase, tokens.ColorAccentPrimary)
			r.Border(b, tokens.RadiusBase, tokens.GeometryBorderWidth, tokens.ColorBorderArtwork)
		}).WithFlex(fluidui.FlexStyle{Width: fluidui.Px(188), Height: fluidui.Px(266), NoShrink: true})
		return fluidui.FlexColumn(
			poster,
			fluidui.Text(title).FontSize(tokens.FontSizeSm).Weight(tokens.FontWeightSemibold),
			captionText(subtitle),
		).Gap(tokens.Space4).Align(fluidui.AlignCenter)
	}

	content := fluidui.FlexColumn(
		groupBox("Score badges", scoreRow),
		groupBox("Formatted scores", formattedRow),
		groupBox("Meters", meters),
		groupBox("Media cards",
			fluidui.FlexRow(
				posterCard("Example Movie A", "Movie · 2020"),
				posterCard("Example Series A", "TV · Season 2"),
			).Gap(tokens.Space12),
		),
	).Gap(tokens.Space8).Padding(tokens.Space8)

	return fluidui.ScrollArea(content).WithFlex(fluidui.FlexStyle{Grow: 1, MinHeight: fluidui.Px(0)})
}
