package ui

import (
	"fmt"
	"strings"

	"github.com/actions-bot-builder/dotfiles/style-debugger-wails-fluidui/internal/tokens"
	"github.com/wailsapp/wails/v3/pkg/fluidui"
)

type listEntry struct {
	ID       string
	Title    string
	Subtitle string
	Badge    string
	Pinned   bool
	IsError  bool
}

func (sh *Shell) buildViewsDelegatesPage() fluidui.Element {
	allItems := []listEntry{
		{ID: "media-library", Title: "Media library", Subtitle: "~/Videos", Badge: "128 items"},
		{ID: "catalog-provider", Title: "Catalog provider", Subtitle: "External metadata", Badge: "API", Pinned: true},
		{ID: "last-garden", Title: "The Last Garden", Subtitle: "Poster not found", Badge: "ERROR", IsError: true},
		{ID: "theme-accent", Title: "Theme accent", Subtitle: "Blue palette token", Badge: "#4263EB"},
		{ID: "recently-added", Title: "Recently added", Subtitle: "3 of 8 selected", Badge: "GROUP"},
		{ID: "pinned-titles", Title: "Pinned titles", Subtitle: "Always shown first", Badge: "PINNED", Pinned: true},
	}
	visibleItems := fluidui.NewProperty(allItems)
	cardItems := fluidui.NewProperty(allItems[:4])
	selectedItem := fluidui.NewProperty(allItems[0])
	status := fluidui.NewProperty("Selected: Media library")
	pinned := make(map[string]*fluidui.Property[bool], len(allItems))
	for _, item := range allItems {
		pinned[item.ID] = fluidui.NewProperty(item.Pinned)
	}

	applyFilter := func(query string) {
		needle := strings.ToLower(strings.TrimSpace(query))
		if needle == "" {
			visibleItems.Set(allItems)
			return
		}
		filtered := make([]listEntry, 0, len(allItems))
		for _, item := range allItems {
			if strings.Contains(strings.ToLower(item.Title+" "+item.Subtitle+" "+item.Badge), needle) {
				filtered = append(filtered, item)
			}
		}
		visibleItems.Set(filtered)
		if len(filtered) > 0 {
			selectedItem.Set(filtered[0])
		}
	}

	filterRow := fluidui.FlexRow(
		qLineEdit(fluidui.NewInput(fluidui.InputProps{
			Placeholder: "Filter list delegates…",
			OnChange:    applyFilter,
		}).ID("views-filter")).Grow(1),
		fluidui.NewButton("Copy selection", fluidui.ButtonProps{
			Variant: fluidui.Secondary,
			OnClick: func() {
				if sh.ui == nil || sh.ui.Clipboard == nil {
					sh.setStatus("Clipboard is unavailable")
					return
				}
				item := selectedItem.Get()
				if err := sh.ui.Clipboard.WriteText(item.Title); err != nil {
					sh.setStatus("Copy failed: " + err.Error())
					return
				}
				sh.setStatus("Copied " + item.Title)
			},
		}),
	).Gap(tokens.Space6)

	list := fluidui.List(visibleItems, func(item listEntry) fluidui.Element {
		accent := tokens.ColorAccentPrimary
		if item.IsError {
			accent = tokens.ColorAccentDanger
		}
		return fluidui.FlexRow(
			fluidui.NewCustom(func(r *fluidui.Renderer, b fluidui.Rect) {
				r.Fill(b, tokens.RadiusXs, accent)
			}).WithFlex(fluidui.FlexStyle{Width: fluidui.Px(4), Height: fluidui.Px(34), NoShrink: true}),
			fluidui.FlexColumn(
				fluidui.NewText(item.Title, fluidui.TextProps{
					Size:   tokens.FontSizeBase,
					Weight: tokens.FontWeightSemibold,
				}),
				captionText(item.Subtitle),
			).Gap(tokens.Space2).Grow(1),
			pillBadge(item.Badge, map[bool]string{true: "danger", false: "neutral"}[item.IsError]),
		).Gap(tokens.Space6).Align(fluidui.AlignCenter).Padding(tokens.Space6)
	}).Key(func(item listEntry) string { return item.ID }).
		Select(selectedItem).
		OnRow(func(item listEntry) error {
			selectedItem.Set(item)
			status.Set("Selected: " + item.Title)
			sh.setStatus("Selected " + item.Title)
			return nil
		}).
		WithFlex(fluidui.FlexStyle{Grow: 1, MinHeight: fluidui.Px(180)}).
		ID("views-decorated-list")

	listPanel := groupBox("Decorated list delegates", list).
		ID("views-list-panel").
		Fluid()
	listPanel.Widget.Flex.Width = fluidui.Percent(100)
	listPanel.Widget.Flex.Height = fluidui.Percent(100)
	listPanel.Widget.Flex.MinWidth = fluidui.Px(0)
	listPanel.Widget.Flex.MinHeight = fluidui.Px(0)

	removeCard := func(id string) {
		current := cardItems.Get()
		remaining := make([]listEntry, 0, len(current))
		for _, item := range current {
			if item.ID != id {
				remaining = append(remaining, item)
			}
		}
		cardItems.Set(remaining)
		status.Set("Removed card: " + id)
		sh.setStatus("Removed card " + id)
	}
	card := func(item listEntry, interactive bool) fluidui.Element {
		accent := tokens.ColorAccentPrimary
		if item.IsError {
			accent = tokens.ColorAccentDanger
		}
		children := []fluidui.Element{
			fluidui.FlexRow(
				fluidui.NewCustom(func(r *fluidui.Renderer, b fluidui.Rect) {
					r.Fill(b, tokens.RadiusXs, accent)
					r.Text(b, "MEDIA", tokens.FontSizeXs, tokens.FontWeightBold, tokens.ColorTextOnAccent, false)
				}).WithFlex(fluidui.FlexStyle{Width: fluidui.Px(50), Height: fluidui.Px(36), NoShrink: true}),
				fluidui.FlexColumn(
					fluidui.NewText(item.Title, fluidui.TextProps{
						Size:   tokens.FontSizeSm,
						Weight: tokens.FontWeightBold,
					}),
					captionText("Card delegate · "+item.Subtitle),
				).Gap(tokens.Space2).Grow(1),
				pillBadge(item.Badge, map[bool]string{true: "danger", false: "neutral"}[item.IsError]),
			).Gap(tokens.Space6).Align(fluidui.AlignCenter),
		}
		if interactive {
			pin := pinned[item.ID]
			children = append(children, fluidui.FlexRow(
				fluidui.NewButton("Play", fluidui.ButtonProps{
					Variant: fluidui.Ghost,
					OnClick: func() { sh.setStatus("Playing " + item.Title) },
				}),
				fluidui.FlexRow(
					captionText("Pin"),
					fluidui.NewSwitch(fluidui.SwitchProps{
						Checked: pin.Get(),
						OnChange: func(value bool) {
							pin.Set(value)
							sh.setStatus(fmt.Sprintf("%s %s", map[bool]string{true: "Pinned", false: "Unpinned"}[value], item.Title))
						},
					}),
				).Gap(tokens.Space2).Align(fluidui.AlignCenter),
				fluidui.NewButton("Remove", fluidui.ButtonProps{
					Variant: fluidui.Destructive,
					OnClick: func() { removeCard(item.ID) },
				}),
			).Gap(tokens.Space4).Align(fluidui.AlignCenter))
		}
		return fluidui.FlexColumn(children...).
			Gap(tokens.Space4).
			Padding(tokens.Space8).
			Background(fluidui.Solid(tokens.ColorSurfaceDefault)).
			Border(tokens.GeometryBorderWidth, fluidui.Solid(tokens.ColorBorderSubtle)).
			Radius(tokens.RadiusXs)
	}

	interactiveCards := fluidui.List(cardItems, func(item listEntry) fluidui.Element {
		return card(item, true)
	}).Key(func(item listEntry) string { return item.ID }).
		OnRow(func(item listEntry) error {
			selectedItem.Set(item)
			status.Set("Selected card: " + item.Title)
			return nil
		}).
		WithFlex(fluidui.FlexStyle{Grow: 1, MinHeight: fluidui.Px(180)}).
		ID("views-interactive-cards")

	baseCards := fluidui.List(visibleItems, func(item listEntry) fluidui.Element {
		return card(item, false)
	}).Key(func(item listEntry) string { return item.ID }).
		Select(selectedItem).
		WithFlex(fluidui.FlexStyle{Grow: 1, MinHeight: fluidui.Px(180)}).
		ID("views-base-cards")

	cardTabs := fluidui.NewTabs(fluidui.TabsProps{
		Value: "interactive",
		Items: []fluidui.TabItem{
			{Value: "interactive", Text: "Interactive", Children: []fluidui.Element{interactiveCards}},
			{Value: "base", Text: "Base cards", Children: []fluidui.Element{baseCards}},
		},
	}).ID("views-card-tabs").WithFlex(fluidui.FlexStyle{Grow: 1, MinHeight: fluidui.Px(0)})
	cardPanel := groupBox("Card delegates", cardTabs).
		ID("views-card-panel").
		Fluid()
	cardPanel.Widget.Flex.Width = fluidui.Percent(100)
	cardPanel.Widget.Flex.Height = fluidui.Percent(100)
	cardPanel.Widget.Flex.MinWidth = fluidui.Px(0)
	cardPanel.Widget.Flex.MinHeight = fluidui.Px(0)

	tree := fluidui.NewTreeView(fluidui.TreeViewOptions{
		Nodes: []fluidui.TreeNode{
			{ID: "library", Text: "Media library", Detail: "28 items", Branch: true},
			{ID: "shows", Parent: "library", Text: "Shows", Detail: "21 items", Branch: true},
			{ID: "garden", Parent: "shows", Text: "The Last Garden", Detail: "24 episodes"},
			{ID: "movies", Parent: "library", Text: "Movies", Detail: "7 items", Branch: true},
		},
		Expanded: []string{"library", "shows"},
		Guides:   true,
		Flex:     &fluidui.FlexStyle{Grow: 1, MinHeight: fluidui.Px(160)},
		OnSelect: func(id string) {
			status.Set("Selected tree item: " + id)
			sh.setStatus("Selected folder: " + id)
		},
	})

	statusNames := []struct {
		id, name, value string
	}{
		{"library-status", "Media library", "Ready"},
		{"garden-status", "The Last Garden", "Needs artwork"},
		{"provider-status", "Catalog provider", "Connected"},
	}
	statusRows := make([]fluidui.Element, 0, len(statusNames))
	for _, entry := range statusNames {
		value := fluidui.NewProperty(entry.value)
		statusRows = append(statusRows, fluidui.FlexRow(
			captionText(entry.name).WithFlex(fluidui.FlexStyle{Width: fluidui.Px(94), NoShrink: true}),
			qLineEdit(fluidui.NewInput(fluidui.InputProps{
				Value:    value.Get(),
				OnChange: func(text string) { value.Set(text) },
			}).BindValue(value).ID("views-cell-"+entry.id)).Grow(1),
		).Gap(tokens.Space4).Align(fluidui.AlignCenter))
	}
	rightPanel := fluidui.FlexColumn(
		groupBox("Tree delegate", tree).Grow(1),
		groupBox("Editable status cells", statusRows...),
	).Gap(tokens.Space8).Padding(tokens.Space8).ID("views-tree-panel").Fluid()
	rightPanel.Widget.Flex.Width = fluidui.Percent(100)
	rightPanel.Widget.Flex.Height = fluidui.Percent(100)
	rightPanel.Widget.Flex.MinWidth = fluidui.Px(0)
	rightPanel.Widget.Flex.MinHeight = fluidui.Px(0)

	panels := fluidui.NewResizable(fluidui.ResizableProps{
		Options: fluidui.ResizableOptions{
			WithHandle: true,
			Panels: map[string]fluidui.ResizablePanelOptions{
				"views-list-panel": {Size: 34, MinSize: 25},
				"views-card-panel": {Size: 37, MinSize: 25},
				"views-tree-panel": {Size: 29, MinSize: 25},
			},
		},
	}, listPanel, cardPanel, rightPanel).
		ID("views-columns").
		WithFlex(fluidui.FlexStyle{
			Width:     fluidui.Percent(100),
			Height:    fluidui.Px(430),
			MinWidth:  fluidui.Px(0),
			MinHeight: fluidui.Px(360),
		})

	return scrollPage("page-views",
		fluidui.FlexColumn(
			filterRow,
			fluidui.Text("").BindText(status).FontSize(tokens.FontSizeXs).Muted(),
			panels,
		).Gap(tokens.Space6).Padding(tokens.Space8),
	)
}
