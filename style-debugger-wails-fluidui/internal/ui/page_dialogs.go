package ui

import (
	"github.com/actions-bot-builder/dotfiles/style-debugger-wails-fluidui/internal/tokens"
	"github.com/wailsapp/wails/v3/pkg/fluidui"
)

func (sh *Shell) buildDialogsToastsPage() fluidui.Element {
	heading := fluidui.NewProperty("Unsaved changes")
	message := fluidui.NewProperty("This folder has edits that have not been written to disk.")

	grid := fluidui.NewGrid(fluidui.GridStyle{
		Columns: []fluidui.GridTrack{fluidui.FractionTrack(1), fluidui.FractionTrack(1)},
	},
		groupBox("QDialog Variants",
			fluidui.FlexRow(
				fluidui.NewButton("Information", fluidui.ButtonProps{Trigger: "basic-dialog"}),
				fluidui.NewButton("Confirm", fluidui.ButtonProps{Variant: fluidui.Secondary, Trigger: "basic-dialog"}),
				fluidui.NewButton("Destructive", fluidui.ButtonProps{Variant: fluidui.Destructive, Trigger: "basic-dialog"}),
			).Gap(tokens.Space6),
			fluidui.NewInput(fluidui.InputProps{Value: heading.Get()}).BindValue(heading),
			fluidui.NewInput(fluidui.InputProps{Value: message.Get()}).BindValue(message),
		),
		groupBox("InAppToast / ErrorToast",
			fluidui.FlexRow(
				fluidui.NewButton("Info", fluidui.ButtonProps{Variant: fluidui.Secondary, OnClick: func() {
					sh.postToast(heading.Get(), message.Get(), fluidui.Default)
				}}),
				fluidui.NewButton("Success", fluidui.ButtonProps{OnClick: func() {
					sh.postToast(heading.Get(), message.Get(), fluidui.Secondary)
				}}),
				fluidui.NewButton("Error", fluidui.ButtonProps{Variant: fluidui.Destructive, OnClick: func() {
					sh.postToast(heading.Get(), message.Get(), fluidui.Destructive)
				}}),
			).Gap(tokens.Space6),
			toastCard("Saved", "Session persisted.", "success"),
			toastCard("Import failed", "Unsupported codec.", "error"),
		),
		groupBox("Desktop Dialogs",
			fluidui.FlexRow(
				fluidui.NewButton("Issues Dialog", fluidui.ButtonProps{Variant: fluidui.Secondary, Trigger: "issues-dialog"}),
				fluidui.NewButton("Error Details", fluidui.ButtonProps{Variant: fluidui.Secondary, Trigger: "error-details-dialog"}),
				fluidui.NewButton("Shortcuts", fluidui.ButtonProps{Variant: fluidui.Secondary, Trigger: "shortcut-help-dialog"}),
				fluidui.NewButton("UI Settings", fluidui.ButtonProps{Variant: fluidui.Secondary, Trigger: "ui-settings-dialog"}),
				fluidui.NewButton("Preview", fluidui.ButtonProps{Variant: fluidui.Secondary, Trigger: "preview-dialog"}),
			).Gap(tokens.Space6),
		),
		groupBox("Inline Notifications",
			fluidui.NewNotification(fluidui.NotificationProps{
				Title:       "Index up to date",
				Description: "All library items are synchronized.",
				Severity:    fluidui.ToneInfo,
			}),
			fluidui.NewNotification(fluidui.NotificationProps{
				Title:       "Theme applied",
				Description: "Kanagawa Wave tokens loaded from generated constants.",
				Severity:    fluidui.ToneSuccess,
			}),
		),
	).Gap(tokens.Space12).Padding(tokens.Space8)

	return fluidui.ScrollArea(grid).WithFlex(fluidui.FlexStyle{Grow: 1, MinHeight: fluidui.Px(0)})
}
