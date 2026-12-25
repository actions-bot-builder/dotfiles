package ui

import (
	"github.com/actions-bot-builder/dotfiles/style-debugger-wails-fluidui/internal/tokens"
	"github.com/wailsapp/wails/v3/pkg/fluidui"
)

func (sh *Shell) buildComponentsPage() fluidui.Element {
	cfgRef := sh.state.ThemeConfig
	statusText := fluidui.NewProperty("Ready")
	notes := fluidui.NewProperty("~/Videos/Example Show\n~/Videos/Example Movie\n~/Downloads/Media")

	left := groupBox("Master / Detail",
		fluidui.NewInput(fluidui.InputProps{Placeholder: "Search records…"}),
		fluidui.FlexColumn(
			captionText("Document Record #1"),
			captionText("Document Record #2"),
			captionText("Document Record #3"),
			captionText("Document Record #4"),
		).Gap(tokens.Space4),
		fluidui.NewTextarea(fluidui.TextareaProps{
			Value:    "Select a record to inspect its details.",
			Disabled: true,
		}).WithFlex(fluidui.FlexStyle{Width: fluidui.Percent(100), Height: fluidui.Px(140)}),
	)

	right := fluidui.FlexColumn(
		groupBox("Suggested tags",
			fluidui.FlexRow(
				tagBadge("Favorites", cfgRef),
				tagBadge("Watch later", cfgRef),
				tagBadge("Animation", cfgRef),
			).Gap(tokens.Space6),
		),
		groupBox("Custom tags",
			fluidui.FlexRow(
				tagBadge("Recently added", cfgRef),
				tagBadge("Award winner", cfgRef),
			).Gap(tokens.Space6),
		),
		groupBox("Read-only tags",
			fluidui.FlexRow(
				tagBadge("Classics", cfgRef),
				tagBadge("Staff picks", cfgRef),
			).Gap(tokens.Space6),
		),
		groupBox("Notes",
			fluidui.NewTextarea(fluidui.TextareaProps{
				Value:    notes.Get(),
				OnChange: func(v string) { notes.Set(v) },
			}).WithFlex(fluidui.FlexStyle{Width: fluidui.Percent(100), Height: fluidui.Px(88)}),
		),
		groupBox("Auto save",
			fluidui.FlexRow(
				fluidui.NewInput(fluidui.InputProps{Placeholder: "Write a note"}).Grow(1),
				fluidui.NewButton("Save now", fluidui.ButtonProps{
					Variant: fluidui.Secondary,
					OnClick: func() {
						statusText.Set("Saved")
						sh.setStatus("Note saved")
					},
				}),
			).Gap(tokens.Space6),
			fluidui.Text("").BindText(statusText).FontSize(tokens.FontSizeXs).Muted(),
		),
		groupBox("Status",
			fluidui.Text("").BindText(statusText).FontSize(tokens.FontSizeSm),
			fluidui.FlexRow(
				fluidui.NewButton("Success", fluidui.ButtonProps{OnClick: func() { statusText.Set("Changes saved.") }}),
				fluidui.NewButton("Warning", fluidui.ButtonProps{Variant: fluidui.Secondary, OnClick: func() { statusText.Set("Some artwork is missing.") }}),
				fluidui.NewButton("Error", fluidui.ButtonProps{Variant: fluidui.Destructive, OnClick: func() { statusText.Set("Connection refused.") }}),
				fluidui.NewButton("Neutral", fluidui.ButtonProps{Variant: fluidui.Ghost, OnClick: func() { statusText.Set("No changes to save.") }}),
			).Gap(tokens.Space6),
		),
		groupBox("Inset panels",
			fluidui.FlexRow(
				captionText("Media folder"),
				captionText("~/Videos"),
				fluidui.NewButton("Browse", fluidui.ButtonProps{
					Variant: fluidui.Secondary,
					OnClick: func() {
						if sh.actions.ChooseDirectory != nil {
							if chosen, err := sh.actions.ChooseDirectory("Select Media Folder"); err == nil && chosen != "" {
								sh.setStatus("Chosen folder: " + chosen)
							}
						}
					},
				}),
			).Gap(tokens.Space8).Align(fluidui.AlignCenter),
		),
	).Gap(tokens.Space8).Grow(1)

	return fluidui.ScrollArea(
		fluidui.FlexRow(
			left.WithFlex(fluidui.FlexStyle{Width: fluidui.Px(340), NoShrink: true}),
			right,
		).Gap(tokens.Space12).Padding(tokens.Space8),
	).WithFlex(fluidui.FlexStyle{Grow: 1, MinHeight: fluidui.Px(0)})
}
