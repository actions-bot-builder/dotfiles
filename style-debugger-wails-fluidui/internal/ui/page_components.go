package ui

import (
	"fmt"
	"strings"

	"github.com/actions-bot-builder/dotfiles/style-debugger-wails-fluidui/internal/tokens"
	"github.com/wailsapp/wails/v3/pkg/fluidui"
)

func (sh *Shell) buildComponentsPage() fluidui.Element {
	statusText := fluidui.NewProperty("Ready")
	chooseDirectory := func() {
		if sh.actions.ChooseDirectory == nil {
			sh.setStatus("Directory picker is unavailable")
			return
		}
		chosen, err := sh.actions.ChooseDirectory("Select Media Folder")
		if err != nil {
			sh.setStatus("Directory selection failed: " + err.Error())
			return
		}
		if chosen != "" {
			sh.setStatus("Chosen folder: " + chosen)
		}
	}

	records := []listEntry{
		{ID: "record-1", Title: "Document Record #1", Subtitle: "Details for record #1.\n\nThis record is ready for review.", Badge: "READY"},
		{ID: "record-2", Title: "Document Record #2", Subtitle: "Details for record #2.\n\nMetadata was updated today.", Badge: "UPDATED"},
		{ID: "record-3", Title: "Document Record #3", Subtitle: "Details for record #3.\n\nArtwork is still being indexed.", Badge: "INDEXING"},
		{ID: "record-4", Title: "Document Record #4", Subtitle: "Details for record #4.\n\nThis record is ready for review.", Badge: "READY"},
	}
	visibleRecords := fluidui.NewProperty(records)
	selectedRecord := fluidui.NewProperty(records[0])
	selectedTitle := fluidui.NewProperty(records[0].Title)
	selectedDetails := fluidui.NewProperty(records[0].Subtitle)

	filterRecords := func(query string) {
		needle := strings.ToLower(strings.TrimSpace(query))
		if needle == "" {
			visibleRecords.Set(records)
			return
		}
		filtered := make([]listEntry, 0, len(records))
		for _, item := range records {
			if strings.Contains(strings.ToLower(item.Title+" "+item.Subtitle), needle) {
				filtered = append(filtered, item)
			}
		}
		visibleRecords.Set(filtered)
	}

	recordList := fluidui.List(visibleRecords, func(item listEntry) fluidui.Element {
		return fluidui.FlexRow(
			fluidui.FlexColumn(
				fluidui.NewText(item.Title, fluidui.TextProps{
					Size:   tokens.FontSizeSm,
					Weight: tokens.FontWeightSemibold,
				}),
				captionText(item.Badge),
			).Gap(tokens.Space2).Grow(1),
			pillBadge(item.Badge, "neutral"),
		).Gap(tokens.Space6).Align(fluidui.AlignCenter).Padding(tokens.Space6)
	}).Key(func(item listEntry) string { return item.ID }).
		Select(selectedRecord).
		OnRow(func(item listEntry) error {
			selectedTitle.Set(item.Title)
			selectedDetails.Set(item.Subtitle)
			sh.setStatus("Selected " + item.Title)
			return nil
		}).
		WithFlex(fluidui.FlexStyle{Grow: 1, MinHeight: fluidui.Px(100)}).
		ID("components-record-list")

	master := groupBox("Master / Detail",
		qLineEdit(fluidui.NewInput(fluidui.InputProps{
			Placeholder: "Search records…",
			OnChange:    filterRecords,
		})),
		recordList,
		fluidui.Text("").BindText(selectedTitle).FontSize(tokens.FontSizeSm).Weight(tokens.FontWeightBold),
		qTextArea(fluidui.NewTextarea(fluidui.TextareaProps{Disabled: true})).
			BindValue(selectedDetails).
			WithFlex(fluidui.FlexStyle{Width: fluidui.Percent(100), Height: fluidui.Px(132)}),
	).ID("components-master-panel").Fluid()

	suggestedTags := fluidui.NewTagInput(fluidui.TagInputOptions{
		Tags:        []string{"Favorites", "Watch later", "Animation"},
		Placeholder: "Add a suggested tag…",
		MaxTags:     12,
		OnChange: func(change fluidui.TagInputState) {
			statusText.Set(fmt.Sprintf("%d suggested tags", len(change.Tags)))
		},
	}).ID("components-suggested-tags").WithFlex(fluidui.FlexStyle{Width: fluidui.Percent(100)})
	customTags := fluidui.NewTagInput(fluidui.TagInputOptions{
		Tags:        []string{"Recently added", "Award winner"},
		Placeholder: "Add a custom tag…",
		OnChange: func(change fluidui.TagInputState) {
			statusText.Set(fmt.Sprintf("%d custom tags", len(change.Tags)))
		},
	}).ID("components-custom-tags").WithFlex(fluidui.FlexStyle{Width: fluidui.Percent(100)})
	readOnlyTags := fluidui.NewTagInput(fluidui.TagInputOptions{
		Tags:     []string{"Classics", "Award winners", "Staff picks"},
		Disabled: true,
	}).ID("components-readonly-tags").WithFlex(fluidui.FlexStyle{Width: fluidui.Percent(100)})

	notes := fluidui.NewProperty("Drag the divider to resize this note and its preview.")
	noteEditor := qTextArea(fluidui.NewTextarea(fluidui.TextareaProps{
		Value:    notes.Get(),
		OnChange: func(value string) { notes.Set(value) },
	})).ID("components-notes-editor").Fluid()
	notePreview := fluidui.FlexColumn(
		sectionLabel("Preview"),
		fluidui.Text("").BindText(notes).FontSize(tokens.FontSizeSm),
	).ID("components-notes-preview").Gap(tokens.Space4).Padding(tokens.Space8).Fluid()
	notesSplit := fluidui.NewResizable(fluidui.ResizableProps{
		Options: fluidui.ResizableOptions{
			Vertical:   true,
			WithHandle: true,
			Panels: map[string]fluidui.ResizablePanelOptions{
				"components-notes-editor":  {Size: 60, MinSize: 35},
				"components-notes-preview": {Size: 40, MinSize: 25},
			},
		},
	}, noteEditor, notePreview).
		ID("components-notes-split").
		WithFlex(fluidui.FlexStyle{
			Width:  fluidui.Percent(100),
			Height: fluidui.Px(220),
		})

	directoryInput := qLineEdit(fluidui.NewInput(fluidui.InputProps{
		Placeholder: "Type a path, e.g. ~/Videos",
	})).Grow(1)
	directoryRow := fluidui.FlexRow(
		directoryInput,
		fluidui.NewButton("Browse", fluidui.ButtonProps{
			Variant: fluidui.Secondary,
			OnClick: chooseDirectory,
		}),
	).Gap(tokens.Space6)

	searchItems := []string{
		"The Last Garden",
		"Summer Roads",
		"Quiet City",
		"Blue Horizon",
		"The Long Weekend",
	}
	visibleSearchItems := fluidui.NewProperty(searchItems)
	filterSearchItems := func(query string) {
		needle := strings.ToLower(strings.TrimSpace(query))
		if needle == "" {
			visibleSearchItems.Set(searchItems)
			return
		}
		filtered := make([]string, 0, len(searchItems))
		for _, item := range searchItems {
			if strings.Contains(strings.ToLower(item), needle) {
				filtered = append(filtered, item)
			}
		}
		visibleSearchItems.Set(filtered)
	}
	searchList := fluidui.List(visibleSearchItems, func(item string) fluidui.Element {
		return fluidui.Text(item).FontSize(tokens.FontSizeSm).Padding(tokens.Space6)
	}).Key(func(item string) string { return item }).
		OnRow(func(item string) error {
			sh.setStatus("Selected " + item)
			return nil
		}).
		WithFlex(fluidui.FlexStyle{MinHeight: fluidui.Px(120)}).
		ID("components-search-list")

	rightContent := fluidui.FlexColumn(
		groupBox("Suggested tags", suggestedTags),
		groupBox("Custom tags", customTags),
		groupBox("Read-only tags", readOnlyTags),
		groupBox("Notes", notesSplit),
		groupBox("Path", directoryRow),
		groupBox("Status",
			fluidui.Text("").BindText(statusText).FontSize(tokens.FontSizeSm),
			fluidui.FlexRow(
				fluidui.NewButton("Success", fluidui.ButtonProps{OnClick: func() { statusText.Set("Changes saved.") }}),
				fluidui.NewButton("Warning", fluidui.ButtonProps{Variant: fluidui.Secondary, OnClick: func() { statusText.Set("Some artwork is missing.") }}),
				fluidui.NewButton("Error", fluidui.ButtonProps{Variant: fluidui.Destructive, OnClick: func() { statusText.Set("Connection refused.") }}),
				fluidui.NewButton("Neutral", fluidui.ButtonProps{Variant: fluidui.Ghost, OnClick: func() { statusText.Set("No changes to save.") }}),
			).Gap(tokens.Space6),
		),
		groupBox("Search",
			qLineEdit(fluidui.NewInput(fluidui.InputProps{
				Placeholder: "Filter titles…",
				OnChange:    filterSearchItems,
			})),
			searchList,
		),
		groupBox("Inset panels",
			fluidui.FlexRow(
				captionText("Media index is up to date"),
				fluidui.NewButton("Details", fluidui.ButtonProps{Variant: fluidui.Ghost, OnClick: func() { sh.setStatus("Media index details") }}),
			).Gap(tokens.Space8).Align(fluidui.AlignCenter),
			fluidui.FlexRow(
				captionText("Media folder"),
				captionText("~/Videos"),
				fluidui.NewButton("Browse", fluidui.ButtonProps{
					Variant: fluidui.Ghost,
					OnClick: chooseDirectory,
				}),
			).Gap(tokens.Space8).Align(fluidui.AlignCenter),
			fluidui.FlexRow(
				fluidui.NewButton("Refresh", fluidui.ButtonProps{Variant: fluidui.Ghost, OnClick: func() { sh.setStatus("Refresh requested") }}),
				fluidui.NewButton("Rebuild index", fluidui.ButtonProps{Variant: fluidui.Ghost, OnClick: func() { sh.setStatus("Index rebuild requested") }}),
				fluidui.NewButton("Settings", fluidui.ButtonProps{Variant: fluidui.Ghost, Trigger: "ui-settings-dialog"}),
			).Gap(tokens.Space6),
		),
	).Gap(tokens.Space8).Padding(tokens.Space8).Fluid()

	detail := fluidui.ScrollArea(rightContent).
		ID("components-detail-panel").
		Fluid().
		WithFlex(fluidui.FlexStyle{
			Width:     fluidui.Percent(100),
			Grow:      1,
			MinWidth:  fluidui.Px(0),
			MinHeight: fluidui.Px(0),
		})

	return fluidui.NewResizable(fluidui.ResizableProps{
		Options: fluidui.ResizableOptions{
			WithHandle: true,
			Panels: map[string]fluidui.ResizablePanelOptions{
				"components-master-panel": {Size: 38, MinSize: 26, MaxSize: 52},
				"components-detail-panel": {Size: 62, MinSize: 48},
			},
		},
	}, master, detail).
		ID("page-components").
		WithFlex(fluidui.FlexStyle{
			Width:     fluidui.Percent(100),
			Grow:      1,
			MinWidth:  fluidui.Px(0),
			MinHeight: fluidui.Px(0),
		})
}
