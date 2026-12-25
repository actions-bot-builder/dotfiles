package ui

import (
	"fmt"
	"image/color"
	"sort"

	"github.com/actions-bot-builder/dotfiles/style-debugger-wails-fluidui/internal/theme"
	"github.com/actions-bot-builder/dotfiles/style-debugger-wails-fluidui/internal/tokens"
	"github.com/wailsapp/wails/v3/pkg/fluidui"
)

func (sh *Shell) buildThemeEditorDialog() fluidui.Element {
	draft := sh.state.ThemeConfig.Get().Clone()
	var rows []fluidui.Element

	for _, entry := range theme.EditorTokens {
		tok := entry
		cur := draft.Color(tok.Name, tokens.ColorAccentPrimary)
		hexInput := qLineEdit(fluidui.NewInput(fluidui.InputProps{
			Value: draft.Colors[tok.Name],
			OnChange: func(v string) {
				if norm, ok := theme.ParseHexColor(v); ok {
					draft.Colors[tok.Name] = norm
					sh.state.ThemeConfig.Set(draft.Clone())
					sh.applyTheme()
					sh.setStatus("Changed " + tok.Label)
				}
			},
		})).WithFlex(fluidui.FlexStyle{
			Width:     fluidui.Px(110),
			Height:    fluidui.Px(qLineEditHeight),
			MinHeight: fluidui.Px(qLineEditHeight),
			NoShrink:  true,
		})

		rows = append(rows, fluidui.FlexRow(
			captionText(tok.Label).Grow(1),
			colorSwatchBox(cur),
			hexInput,
		).Gap(tokens.Space6).Align(fluidui.AlignCenter))
	}

	list := fluidui.ScrollArea(
		fluidui.FlexColumn(rows...).Gap(tokens.Space4),
	).WithFlex(fluidui.FlexStyle{Height: fluidui.Px(320), Width: fluidui.Percent(100)})

	return fluidui.NewDialog(fluidui.DialogProps{
		Title:       "Theme editor",
		Description: "Every change is previewed instantly across the FluidUI surface.",
	},
		list,
		fluidui.FlexRow(
			fluidui.NewButton("Reset to Defaults", fluidui.ButtonProps{
				Variant: fluidui.Destructive,
				OnClick: func() {
					draft = theme.DefaultConfig()
					sh.state.ThemeConfig.Set(draft.Clone())
					sh.applyTheme()
					sh.setStatus("Theme reset to Kanagawa Wave defaults")
				},
			}),
			fluidui.NewButton("Close", fluidui.ButtonProps{
				Variant:     fluidui.Secondary,
				CloseTarget: "theme-editor-dialog",
			}),
			fluidui.NewButton("Apply", fluidui.ButtonProps{
				OnClick: func() {
					changes := theme.DiffConfigs(sh.state.Baseline, draft)
					sh.state.Baseline = draft.Clone()
					sh.setStatus(fmt.Sprintf("Applied %d theme change(s)", len(changes)))
					if sh.ui != nil {
						_ = sh.ui.CloseOverlay("theme-editor-dialog")
					}
				},
			}),
		).Gap(tokens.Space6).Justify(fluidui.JustifyEnd),
	).ID("theme-editor-dialog")
}

func (sh *Shell) buildComponentDebugDialog() fluidui.Element {
	report := "No live UI attached yet."
	if sh.ui != nil {
		report = fmt.Sprintf(
			"Root viewport: %.0fx%.0f\nActive tab: %s\nDark mode: %t\nIssues open: %d",
			sh.ui.Viewport.W,
			sh.ui.Viewport.H,
			sh.state.Page.Get(),
			sh.state.Dark.Get(),
			len(sh.state.Issues.Get()),
		)
	}
	return fluidui.NewDialog(fluidui.DialogProps{
		Title:       "Component debug tree",
		Description: "Runtime geometry and state summary for the active FluidUI window.",
	},
		qTextArea(fluidui.NewTextarea(fluidui.TextareaProps{
			Value:    report,
			Disabled: true,
		})).WithFlex(fluidui.FlexStyle{Width: fluidui.Percent(100), Height: fluidui.Px(180)}),
		fluidui.FlexRow(
			fluidui.NewButton("Close", fluidui.ButtonProps{CloseTarget: "debug-tree-dialog"}),
		).Justify(fluidui.JustifyEnd),
	).ID("debug-tree-dialog")
}

func (sh *Shell) buildIssuesDialog() fluidui.Element {
	sample := append([]IssueEntry{}, sh.state.Issues.Get()...)
	if len(sample) == 0 {
		sample = []IssueEntry{
			{Key: "none", Severity: "warning", Summary: "No open issues", Detail: "Use Issues menu to add sample warnings or errors.", Count: 0},
		}
	}
	sort.Slice(sample, func(i, j int) bool {
		return sample[i].Severity == "error" && sample[j].Severity != "error"
	})

	rows := make([]fluidui.Element, 0, len(sample))
	for _, entry := range sample {
		variant := "warning"
		if entry.Severity == "error" {
			variant = "danger"
		}
		rows = append(rows, fluidui.FlexRow(
			pillBadge(entry.Severity, variant),
			fluidui.FlexColumn(
				fluidui.Text(entry.Summary).Weight(tokens.FontWeightSemibold),
				captionText(entry.Detail),
			).Gap(tokens.Space2).Grow(1),
		).Gap(tokens.Space8).Align(fluidui.AlignCenter))
	}

	return fluidui.NewDialog(fluidui.DialogProps{
		Title:       "Issues",
		Description: "Warnings and errors reported by the gallery.",
	},
		fluidui.ScrollArea(fluidui.FlexColumn(rows...).Gap(tokens.Space6)).
			WithFlex(fluidui.FlexStyle{Height: fluidui.Px(220), Width: fluidui.Percent(100)}),
		fluidui.FlexRow(
			fluidui.NewButton("Add warning", fluidui.ButtonProps{
				Variant: fluidui.Secondary,
				OnClick: func() {
					sh.state.AddSampleIssue("warning")
					sh.invalidate()
				},
			}),
			fluidui.NewButton("Dismiss", fluidui.ButtonProps{
				CloseTarget: "issues-dialog",
				OnClick:     func() { sh.state.ClearIssues() },
			}),
		).Gap(tokens.Space6).Justify(fluidui.JustifyEnd),
	).ID("issues-dialog")
}

func (sh *Shell) buildErrorDetailsDialog() fluidui.Element {
	detail := "HTTP 502 GET /api/v1/library\nCode: bad_gateway\nMessage: The server did not answer in time.\n\n{\n  \"code\": \"bad_gateway\",\n  \"detail\": \"Upstream timeout\"\n}"
	return fluidui.NewDialog(fluidui.DialogProps{
		Title:       "Request Details",
		Description: "Diagnostic payload matching CommonUI ErrorDetailsDialog.",
	},
		qTextArea(fluidui.NewTextarea(fluidui.TextareaProps{
			Value:    detail,
			Disabled: true,
		})).WithFlex(fluidui.FlexStyle{Width: fluidui.Percent(100), Height: fluidui.Px(180)}),
		fluidui.FlexRow(
			fluidui.NewButton("Close", fluidui.ButtonProps{CloseTarget: "error-details-dialog"}),
		).Justify(fluidui.JustifyEnd),
	).ID("error-details-dialog")
}

func (sh *Shell) buildShortcutHelpDialog() fluidui.Element {
	entries := [][2]string{
		{"Ctrl+F", "Focus search"},
		{"Ctrl+S", "Save configuration"},
		{"Ctrl+Q", "Quit application"},
		{"Esc", "Close active popover or dialog"},
	}
	grid := make([]fluidui.Element, 0, len(entries)*2)
	for _, pair := range entries {
		grid = append(grid,
			fluidui.Text(pair[0]).Weight(tokens.FontWeightBold),
			captionText(pair[1]),
		)
	}
	return fluidui.NewDialog(fluidui.DialogProps{
		Title: "Keyboard Shortcuts",
	},
		fluidui.NewGrid(fluidui.GridStyle{
			Columns: []fluidui.GridTrack{fluidui.FixedTrack(96), fluidui.FractionTrack(1)},
		}, grid...).Gap(tokens.Space6),
		fluidui.FlexRow(
			fluidui.NewButton("Close", fluidui.ButtonProps{CloseTarget: "shortcut-help-dialog"}),
		).Justify(fluidui.JustifyEnd),
	).ID("shortcut-help-dialog")
}

func (sh *Shell) buildUiSettingsDialog() fluidui.Element {
	scale := fluidui.NewProperty(100.0)
	return fluidui.NewDialog(fluidui.DialogProps{
		Title:       "Interface",
		Description: "UI scale applies on next restart.",
	},
		fluidui.NewField(fluidui.FieldProps{Label: "UI Scale (%)"},
			fluidui.NewSlider(fluidui.SliderProps{
				Value:    100,
				Min:      75,
				Max:      200,
				Step:     5,
				OnChange: func(v float64) { scale.Set(v) },
			}),
		),
		fluidui.Text("").BindText(fluidui.NewProperty("Current: 100%")).FontSize(tokens.FontSizeXs).Muted(),
		fluidui.FlexRow(
			fluidui.NewButton("Cancel", fluidui.ButtonProps{Variant: fluidui.Ghost, CloseTarget: "ui-settings-dialog"}),
			fluidui.NewButton("Save", fluidui.ButtonProps{
				CloseTarget: "ui-settings-dialog",
				OnClick: func() {
					sh.setStatus(fmt.Sprintf("Saved UI scale %.0f%%", scale.Get()))
				},
			}),
		).Gap(tokens.Space6).Justify(fluidui.JustifyEnd),
	).ID("ui-settings-dialog")
}

func (sh *Shell) buildPreviewDialog() fluidui.Element {
	return fluidui.NewDialog(fluidui.DialogProps{
		Title:       "Preview",
		Description: "Click Close or press Esc to return.",
	},
		fluidui.NewCustom(func(r *fluidui.Renderer, b fluidui.Rect) {
			r.Fill(b, tokens.RadiusBase, tokens.ColorSurfaceFocused)
			r.Text(fluidui.Rect{X: b.X + 20, Y: b.Y + b.H/2 - 12, W: b.W - 40, H: 24}, "Full-size artwork preview", tokens.FontSizeLg, tokens.FontWeightBold, tokens.ColorAccentPrimary, false)
		}).WithFlex(fluidui.FlexStyle{Width: fluidui.Px(420), Height: fluidui.Px(220)}),
		fluidui.FlexRow(
			fluidui.NewButton("Close", fluidui.ButtonProps{CloseTarget: "preview-dialog"}),
		).Justify(fluidui.JustifyEnd),
	).ID("preview-dialog")
}

func (sh *Shell) buildBasicDialog() fluidui.Element {
	return fluidui.NewDialog(fluidui.DialogProps{
		Title:       "Apply theme?",
		Description: "The gallery will re-read the Kanagawa Wave tokens and repaint.",
	},
		fluidui.FlexRow(
			fluidui.NewButton("Cancel", fluidui.ButtonProps{Variant: fluidui.Ghost, CloseTarget: "basic-dialog"}),
			fluidui.NewButton("OK", fluidui.ButtonProps{
				CloseTarget: "basic-dialog",
				OnClick: func() {
					sh.postToast("Applied", "Kanagawa Wave tokens refreshed.", fluidui.Default)
				},
			}),
		).Gap(tokens.Space6).Justify(fluidui.JustifyEnd),
	).ID("basic-dialog")
}

func (sh *Shell) buildDestructiveDialog() fluidui.Element {
	return fluidui.NewDialog(fluidui.DialogProps{
		Title:       "Delete selected item?",
		Description: "This action cannot be undone.",
	},
		fluidui.FlexRow(
			fluidui.NewButton("Cancel", fluidui.ButtonProps{
				Variant:     fluidui.Ghost,
				CloseTarget: "destructive-dialog",
			}),
			fluidui.NewButton("Delete", fluidui.ButtonProps{
				Variant:     fluidui.Destructive,
				CloseTarget: "destructive-dialog",
				OnClick: func() {
					sh.postToast("Deleted", "The selected item was removed.", fluidui.Destructive)
				},
			}).ID("destructive-dialog-confirm"),
		).Gap(tokens.Space6).Justify(fluidui.JustifyEnd),
	).ID("destructive-dialog")
}

// Keep color package imported cleanly if extended with swatches.
var _ color.NRGBA
