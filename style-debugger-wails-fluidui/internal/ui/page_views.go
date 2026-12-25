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

	query := fluidui.NewProperty("")
	visible := fluidui.NewProperty(allItems)
	selectedItem := fluidui.NewProperty(allItems[0])

	applyFilter := func(q string) {
		query.Set(q)
		needle := strings.ToLower(strings.TrimSpace(q))
		if needle == "" {
			visible.Set(allItems)
			return
		}
		var out []listEntry
		for _, item := range allItems {
			hay := strings.ToLower(item.Title + " " + item.Subtitle)
			if strings.Contains(hay, needle) {
				out = append(out, item)
			}
		}
		visible.Set(out)
	}

	searchRow := fluidui.FlexRow(
		fluidui.NewInput(fluidui.InputProps{
			Placeholder: "Filter items…",
			OnChange:    applyFilter,
		}).Grow(1),
		fluidui.NewButton("Switch view", fluidui.ButtonProps{
			Variant: fluidui.Secondary,
			OnClick: func() { sh.setStatus("Switched list view") },
		}),
		fluidui.NewButton("Copy selection", fluidui.ButtonProps{
			Variant: fluidui.Secondary,
			OnClick: func() { sh.setStatus("Copied " + selectedItem.Get().Title) },
		}),
	).Gap(tokens.Space6)

	listCol := fluidui.FlexColumn(
		sectionLabel("List items"),
		fluidui.List(visible, func(item listEntry) fluidui.Element {
			row := fluidui.FlexRow(
				fluidui.FlexColumn(
					fluidui.NewText(item.Title, fluidui.TextProps{
						Size:   tokens.FontSizeBase,
						Weight: tokens.FontWeightBold,
					}),
					captionText(item.Subtitle),
				).Gap(tokens.Space2).Grow(1),
				pillBadge(item.Badge, map[bool]string{true: "danger", false: "neutral"}[item.IsError]),
			).Gap(tokens.Space8).Align(fluidui.AlignCenter).Padding(tokens.Space6)
			return row
		}).Key(func(item listEntry) string { return item.ID }).Select(selectedItem).
			WithFlex(fluidui.FlexStyle{Grow: 1, MinHeight: fluidui.Px(220)}),
	).Gap(tokens.Space6).Grow(1)

	treeNodes := []fluidui.TreeNode{
		{ID: "library", Text: "Media library", Detail: "28 items", Branch: true},
		{ID: "shows", Parent: "library", Text: "Shows", Detail: "21 items", Branch: true},
		{ID: "garden", Parent: "shows", Text: "The Last Garden", Detail: "24 episodes"},
		{ID: "movies", Parent: "library", Text: "Movies", Detail: "7 items", Branch: true},
	}
	tree := fluidui.NewTreeView(fluidui.TreeViewOptions{
		Nodes:    treeNodes,
		Expanded: []string{"library", "shows"},
		Guides:   true,
		Flex:     &fluidui.FlexStyle{Grow: 1, MinHeight: fluidui.Px(140)},
		OnSelect: func(id string) {
			sh.setStatus("Selected folder: " + id)
		},
	})

	sample := sh.state.Gallery.Rows(0, 60)
	tableRows := make([]fluidui.DataTableRow, 0, len(sample.Rows))
	for _, r := range sample.Rows {
		tableRows = append(tableRows, fluidui.DataTableRow{
			ID: r.ID,
			Cells: map[string]string{
				"id":       r.ID,
				"title":    r.Title,
				"rating":   fmt.Sprintf("%d", r.Rating),
				"status":   r.Status,
				"duration": r.Duration,
			},
		})
	}
	table := fluidui.NewDataTable(fluidui.DataTableOptions{
		PageSize:   10,
		Selectable: true,
		Columns: []fluidui.DataTableColumn{
			{ID: "id", Label: "ID", Sortable: true, Filterable: true},
			{ID: "title", Label: "Title", Sortable: true, Filterable: true},
			{ID: "rating", Label: "Rating", Sortable: true},
			{ID: "status", Label: "Status", Sortable: true, Filterable: true},
			{ID: "duration", Label: "Duration", Sortable: true},
		},
		Rows: tableRows,
	}).WithFlex(fluidui.FlexStyle{Grow: 1, MinHeight: fluidui.Px(220)})

	rightCol := fluidui.FlexColumn(
		sectionLabel("Folders and items"),
		tree,
		sectionLabel(fmt.Sprintf("DataTable (%d loaded of %d total rows)", len(sample.Rows), sample.Total)),
		table,
	).Gap(tokens.Space6).Grow(2)

	body := fluidui.FlexRow(listCol, rightCol).Gap(tokens.Space12).Grow(1)
	_ = query
	return fluidui.ScrollArea(
		fluidui.FlexColumn(searchRow, body).Gap(tokens.Space8).Padding(tokens.Space8),
	).WithFlex(fluidui.FlexStyle{Grow: 1, MinHeight: fluidui.Px(0)})
}
