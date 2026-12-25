package ui

import (
	"fmt"
	"time"

	"github.com/actions-bot-builder/dotfiles/style-debugger-wails-fluidui/internal/tokens"
	"github.com/wailsapp/wails/v3/pkg/fluidui"
)

func (sh *Shell) buildStandardWidgetsPage() fluidui.Element {
	sliderVal := fluidui.NewProperty(65.0)
	dateText := fluidui.NewProperty("19 11 2025")
	groupEnabled := fluidui.NewProperty(true)
	selectedRadio := fluidui.NewProperty("a")
	selectedSeg := fluidui.NewProperty("week")
	clearableText := fluidui.NewProperty("Editable text with clear button")
	passwordInput := qLineEdit(fluidui.NewInput(fluidui.InputProps{
		Value: "Example password",
	}).ID("standard-password-input"))
	passwordInput.Widget.Password = true

	buttons := groupBox("QPushButton & SmallButton Variants",
		fluidui.NewButton("Standard QPushButton", fluidui.ButtonProps{
			OnClick: func() { sh.setStatus("Standard button clicked") },
		}),
		fluidui.NewButton("Accent Primary Action", fluidui.ButtonProps{
			OnClick: func() { sh.setStatus("Accent primary clicked") },
		}),
		fluidui.NewButton("Warning / Remove Action", fluidui.ButtonProps{
			Variant: fluidui.Destructive,
		}),
		fluidui.NewToggle("Checkable Button (Toggle On)", fluidui.ToggleProps{Pressed: true}),
		fluidui.NewButton("Disabled QPushButton", fluidui.ButtonProps{Disabled: true}),
		fluidui.FlexRow(
			fluidui.NewButton("Small", fluidui.ButtonProps{Variant: fluidui.Secondary}),
			fluidui.NewButton("AutoRaise", fluidui.ButtonProps{Variant: fluidui.Ghost}),
			fluidui.NewDropdownMenu("Menu Action", fluidui.DropdownMenuProps{
				Options: []fluidui.SelectOption{
					{Value: "open", Label: "Open"},
					{Value: "duplicate", Label: "Duplicate"},
					{Value: "delete", Label: "Delete", Disabled: true},
				},
			}),
		).Gap(tokens.Space4),
		captionText("Segmented QButtonGroup Selection:"),
		fluidui.FlexRow(
			segmentedItem("Day", "day", selectedSeg),
			segmentedItem("Week", "week", selectedSeg),
			segmentedItem("Month", "month", selectedSeg),
			segmentedItem("Year", "year", selectedSeg),
		).Gap(tokens.Space2),
	)

	choices := groupBox("QCheckBox & QRadioButton Controls",
		checkRow("Unchecked QCheckBox", false, false),
		checkRow("Checked QCheckBox", true, false),
		checkRow("Disabled Checked", true, true),
		checkRow("Disabled Unchecked", false, true),
		captionText("Radio group:"),
		radioRow("Radio Option A (Active)", "a", selectedRadio),
		radioRow("Radio Option B", "b", selectedRadio),
	)

	inputs := groupBox("QLineEdit & QComboBox Validation States",
		qLineEdit(fluidui.NewInput(fluidui.InputProps{Placeholder: "Standard QLineEdit with placeholder…"})),
		fluidui.FlexRow(
			qLineEdit(fluidui.NewInput(fluidui.InputProps{Value: clearableText.Get()}).BindValue(clearableText)).Grow(1),
			fluidui.NewButton("Clear", fluidui.ButtonProps{
				Variant: fluidui.Ghost,
				OnClick: func() { clearableText.Set("") },
			}),
		).Gap(tokens.Space2),
		fluidui.FlexRow(
			qLineEdit(fluidui.NewInput(fluidui.InputProps{Value: "~/Projects/my-app"})).Grow(1),
			fluidui.NewButton("Browse", fluidui.ButtonProps{
				Variant: fluidui.Secondary,
				OnClick: func() {
					if sh.actions.ChooseDirectory != nil {
						if dir, err := sh.actions.ChooseDirectory("Select Directory"); err == nil && dir != "" {
							sh.setStatus("Selected " + dir)
						}
					}
				},
			}),
		).Gap(tokens.Space4),
		fluidui.FlexColumn(
			qLineEdit(fluidui.NewInput(fluidui.InputProps{Value: "Valid input: /home/user/Documents"})),
			fluidui.Text("Path exists").Color(tokens.ColorAccentSuccess).FontSize(tokens.FontSizeXs),
		).Gap(tokens.Space2),
		qLineEdit(fluidui.NewInput(fluidui.InputProps{
			Value:   "Error: Invalid directory path not found",
			Invalid: true,
		})),
		passwordInput,
		qLineEdit(fluidui.NewInput(fluidui.InputProps{Value: "Disabled Line Edit", Disabled: true})),
		fluidui.NewSelect(fluidui.SelectProps{
			Value: "one",
			Options: []fluidui.SelectOption{
				{Value: "one", Label: "Selection Option 1"},
				{Value: "two", Label: "Selection Option 2"},
				{Value: "three", Label: "Selection Option 3"},
			},
		}),
	)

	numeric := groupBox("Numeric, Sliders, Dials & Progress",
		fluidui.NewSlider(fluidui.SliderProps{
			Value: 65,
			Min:   0,
			Max:   100,
			Step:  1,
			OnChange: func(v float64) {
				sliderVal.Set(v)
				sh.invalidate()
			},
		}),
		fluidui.FlexRow(
			dialWidget(sliderVal, 0, 100),
			lcdNumber(sliderVal),
		).Gap(tokens.Space12).Align(fluidui.AlignCenter),
		fluidui.NewProgress(0.65),
		meterBar(sliderVal, 100, "Slider meter", tokens.ColorAccentPrimary),
	)

	calendar := groupBox("QDateTimeEdit & Calendar",
		qLineEdit(fluidui.NewInput(fluidui.InputProps{Value: dateText.Get()}).BindValue(dateText)),
		fluidui.NewCalendar(fluidui.CalendarProps{
			Options: fluidui.CalendarOptions{
				WeekStartsOn: time.Monday,
				Formatters: fluidui.CalendarFormatters{
					Caption: func(month time.Time) string { return month.Format("January 2006") },
				},
			},
			OnMonthChange: func(m time.Time) {
				dateText.Set(m.Format("02 01 2006"))
				sh.invalidate()
			},
		}).ID("gallery-calendar"),
	)

	typography := groupBox("Typography, Badges & Checkable Groups",
		fluidui.NewText("Heading 1 — 15px Bold Accent", fluidui.TextProps{
			Size:   tokens.FontSizeTitle,
			Weight: tokens.FontWeightBold,
		}),
		sectionLabel("Section Heading — 11px Bold"),
		fluidui.Text("Standard Body Text (@text on @window)"),
		captionText("Muted descriptive text (@muted)"),
		fluidui.FlexRow(
			pillBadge("SUCCESS", "success"),
			pillBadge("WARNING", "warning"),
			pillBadge("ERROR", "danger"),
		).Gap(tokens.Space6),
		fluidui.FlexRow(
			fluidui.NewSwitch(fluidui.SwitchProps{
				Checked:  groupEnabled.Get(),
				OnChange: func(on bool) { groupEnabled.Set(on) },
			}),
			captionText("Checkable group enabled"),
		).Gap(tokens.Space6).Align(fluidui.AlignCenter),
		qLineEdit(fluidui.NewInput(fluidui.InputProps{Value: "Controlled by groupbox switch"})),
	)

	advanced := groupBox("Advanced Inputs & Buttons",
		commandLinkCard(
			"Command Link Button",
			"Action description text below title",
			func() { sh.setStatus("Command link clicked") },
		),
		fluidui.NewSelect(fluidui.SelectProps{
			Value: "atkinson",
			Options: []fluidui.SelectOption{
				{Value: "atkinson", Label: "Atkinson Hyperlegible Next"},
				{Value: "mono", Label: "JetBrainsMono Nerd Font"},
			},
		}),
		qLineEdit(fluidui.NewInput(fluidui.InputProps{Value: "Ctrl+Shift+X", Disabled: true})),
		fluidui.FlexRow(
			fluidui.NewButton("OK", fluidui.ButtonProps{OnClick: func() { sh.setStatus("OK") }}),
			fluidui.NewButton("Cancel", fluidui.ButtonProps{Variant: fluidui.Secondary, OnClick: func() { sh.setStatus("Cancel") }}),
			fluidui.NewButton("Apply", fluidui.ButtonProps{Variant: fluidui.Ghost, OnClick: func() { sh.setStatus("Apply") }}),
		).Gap(tokens.Space6).Justify(fluidui.JustifyEnd),
	)

	browser := groupBox("Text Display & Browsers",
		fluidui.Text("Rich text & external link integration via Wails Browser API."),
		fluidui.NewButton("Open Wails FluidUI Docs", fluidui.ButtonProps{
			Variant: fluidui.Ghost,
			OnClick: func() {
				if sh.actions.OpenURL != nil {
					sh.actions.OpenURL("https://wails.io/experimental/fluidui/what-to-expect/")
				}
			},
		}),
		captionText("• List item 1"),
		captionText("• List item 2"),
	)

	grid := fluidui.NewGrid(fluidui.GridStyle{
		Columns: []fluidui.GridTrack{
			fluidui.FractionTrack(1),
			fluidui.FractionTrack(1),
			fluidui.FractionTrack(1),
		},
	},
		buttons, choices, inputs,
		numeric, calendar, typography,
		advanced, browser,
	).ID("standard-grid").Gap(tokens.Space12).Padding(tokens.Space8)

	return scrollPage("page-standard", grid)
}

func checkRow(label string, checked, disabled bool) fluidui.Element {
	cb := fluidui.NewCheckbox(fluidui.CheckboxProps{
		Checked:  checked,
		Disabled: disabled,
	})
	return fluidui.FlexRow(cb, fluidui.Text(label).FontSize(tokens.FontSizeSm)).
		Gap(tokens.Space6).Align(fluidui.AlignCenter)
}

func radioRow(label, value string, selected *fluidui.Property[string]) fluidui.Element {
	btn := fluidui.NewButton(label, fluidui.ButtonProps{
		Variant: fluidui.Ghost,
		OnClick: func() { selected.Set(value) },
	})
	dot := fluidui.NewCustom(func(r *fluidui.Renderer, b fluidui.Rect) {
		isSel := selected.Get() == value
		r.Fill(b, b.W/2, tokens.ColorSurfaceDefault)
		borderCol := tokens.ColorBorderDefault
		if isSel {
			borderCol = r.Theme.Primary
			r.Fill(b, b.W/2, tokens.ColorSurfaceSelection)
			inner := b.Inset(4)
			r.Fill(inner, inner.W/2, tokens.ColorTextPrimary)
		}
		r.Border(b, b.W/2, tokens.GeometryBorderWidth, borderCol)
	}).WithFlex(fluidui.FlexStyle{Width: fluidui.Px(16), Height: fluidui.Px(16), NoShrink: true})
	return fluidui.FlexRow(dot, btn).Gap(tokens.Space6).Align(fluidui.AlignCenter)
}

func segmentedItem(label, value string, selected *fluidui.Property[string]) fluidui.Element {
	return fluidui.NewButton(fmt.Sprintf("%s", label), fluidui.ButtonProps{
		Variant: fluidui.Secondary,
		OnClick: func() { selected.Set(value) },
	})
}
