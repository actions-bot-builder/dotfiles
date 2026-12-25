package ui

import (
	"github.com/actions-bot-builder/dotfiles/style-debugger-wails-fluidui/internal/tokens"
	"github.com/wailsapp/wails/v3/pkg/fluidui"
)

func (sh *Shell) buildComponentMatrixPage() fluidui.Element {
	cfgRef := sh.state.ThemeConfig
	meterVal := fluidui.NewProperty(68.0)

	content := fluidui.FlexColumn(
		captionText("40+ components · 52 configurations · 9 groups (mirrors C++ ComponentCatalog)"),
		groupBox("Text inputs",
			fluidui.FlexRow(
				fluidui.NewInput(fluidui.InputProps{Placeholder: "Compact single-line text"}).Grow(1),
				fluidui.NewInput(fluidui.InputProps{Value: "Prefilled value"}).Grow(1),
			).Gap(tokens.Space8),
		),
		groupBox("Buttons and chips",
			fluidui.FlexRow(
				staticScoreBadge(2.0, "2.0", cfgRef),
				staticScoreBadge(6.5, "6.5", cfgRef),
				staticScoreBadge(9.5, "9.5", cfgRef),
				tagBadge("CORE", cfgRef),
				tagBadge("UI", cfgRef),
				tagBadge("DESKTOP", cfgRef),
			).Gap(tokens.Space6).Align(fluidui.AlignCenter),
		),
		groupBox("Panels and popovers",
			toastCard("3 files removed", "Undo available from toast action.", "error"),
			toastCard("Changes saved", "Session persisted to disk.", "success"),
		),
		groupBox("Cards, media and values",
			eqCurveWidget([]float64{0, 2, 4, 2, 0, -1, 1, 3, 2, 0}),
			waveformWidget(0.5, 0.125, 0.375),
			meterBar(meterVal, 100, "Disk usage", tokens.ColorAccentPrimary),
			heatmapWidget([]string{"Mon", "Tue"}, []string{"AM", "PM"}, [][]float64{{1, 4}, {2, 8}}),
		),
		groupBox("Application chrome, Editors & Dialogs",
			fluidui.FlexRow(
				fluidui.NewButton("ErrorDetailsDialog", fluidui.ButtonProps{Variant: fluidui.Secondary, Trigger: "error-details-dialog"}),
				fluidui.NewButton("PreviewDialog", fluidui.ButtonProps{Variant: fluidui.Secondary, Trigger: "preview-dialog"}),
				fluidui.NewButton("ShortcutHelpDialog", fluidui.ButtonProps{Variant: fluidui.Secondary, Trigger: "shortcut-help-dialog"}),
				fluidui.NewButton("IssuesDialog", fluidui.ButtonProps{Variant: fluidui.Secondary, Trigger: "issues-dialog"}),
				fluidui.NewButton("UiSettingsDialog", fluidui.ButtonProps{Variant: fluidui.Secondary, Trigger: "ui-settings-dialog"}),
			).Gap(tokens.Space6),
		),
	).Gap(tokens.Space12).Padding(tokens.Space8)

	return fluidui.ScrollArea(content).WithFlex(fluidui.FlexStyle{Grow: 1, MinHeight: fluidui.Px(0)})
}
