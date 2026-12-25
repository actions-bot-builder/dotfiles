package ui

import (
	"fmt"
	"strings"

	"github.com/actions-bot-builder/dotfiles/style-debugger-wails-fluidui/internal/tokens"
	"github.com/wailsapp/wails/v3/pkg/fluidui"
)

const goSampleCode = `package gallery

// Gallery serves the style debugger's pages.
type Gallery struct {
	Rows  int
	Tree  []Node
}

func (g *Gallery) Sample(limit int) []Row {
	if limit <= 0 {
		return nil
	}
	return g.rows[:limit]
}`

var languageSamples = map[string]string{
	"Go":       goSampleCode,
	"Markdown": "# Style Debugger Markdown Showcase\n\nHighlighted dynamically.\n\n## Features:\n- Semantic color palette\n- Item delegates & hit testing",
	"C++":      "#include <common-qt/theme.h>\n#include <QApplication>\n\nint main(int argc, char *argv[]) {\n    QApplication app(argc, argv);\n    CommonUi::applyTheme(&app);\n    return app.exec();\n}",
	"Python":   "#!/usr/bin/env python3\nimport sys, json\n\ndef main():\n    print(json.dumps({\"status\": \"ok\", \"count\": 42}))",
	"JSON":     "{\n  \"application\": \"style-debugger\",\n  \"version\": \"2.0.0\"\n}",
}

func (sh *Shell) buildEditorSyntaxPage() fluidui.Element {
	language := fluidui.NewProperty("Go")
	code := fluidui.NewProperty(goSampleCode)
	find := fluidui.NewProperty("")
	replace := fluidui.NewProperty("")
	status := fluidui.NewProperty(editorStats(goSampleCode, ""))

	updateStats := func() {
		status.Set(editorStats(code.Get(), find.Get()))
	}

	toolbar := fluidui.FlexRow(
		fluidui.NewSelect(fluidui.SelectProps{
			Value: "Go",
			Options: []fluidui.SelectOption{
				{Value: "Go", Label: "Go"},
				{Value: "Markdown", Label: "Markdown"},
				{Value: "C++", Label: "C++"},
				{Value: "Python", Label: "Python"},
				{Value: "JSON", Label: "JSON"},
			},
			OnChange: func(lang string) {
				language.Set(lang)
				if sample, ok := languageSamples[lang]; ok {
					code.Set(sample)
					updateStats()
					sh.invalidate()
				}
			},
		}).WithFlex(fluidui.FlexStyle{Width: fluidui.Px(130), NoShrink: true}),
		fluidui.NewButton("Reset", fluidui.ButtonProps{
			Variant: fluidui.Secondary,
			OnClick: func() {
				if sample, ok := languageSamples[language.Get()]; ok {
					code.Set(sample)
					updateStats()
					sh.invalidate()
				}
			},
		}),
		fluidui.NewInput(fluidui.InputProps{
			Placeholder: "Find in file…",
			OnChange: func(v string) {
				find.Set(v)
				updateStats()
			},
		}).Grow(1),
		fluidui.NewInput(fluidui.InputProps{
			Placeholder: "Replace with…",
			OnChange:    func(v string) { replace.Set(v) },
		}).Grow(1),
		fluidui.NewButton("Replace", fluidui.ButtonProps{
			OnClick: func() {
				if f := find.Get(); f != "" {
					code.Set(strings.ReplaceAll(code.Get(), f, replace.Get()))
					updateStats()
					sh.invalidate()
				}
			},
		}),
	).Gap(tokens.Space6).Align(fluidui.AlignCenter)

	editor := fluidui.NewTextarea(fluidui.TextareaProps{
		Value: code.Get(),
		OnChange: func(v string) {
			code.Set(v)
			updateStats()
		},
	}).BindValue(code).WithFontFamily(fluidui.MonospaceFont).WithFlex(fluidui.FlexStyle{
		Width:     fluidui.Percent(100),
		Grow:      1,
		MinHeight: fluidui.Px(340),
	})

	footer := fluidui.FlexRow(
		fluidui.Text("").BindText(language).FontSize(tokens.FontSizeXs).Muted(),
		pillBadge("UTF-8", "neutral"),
		fluidui.Text("").BindText(status).FontSize(tokens.FontSizeXs).Muted().Grow(1),
		captionText("Spaces: 4"),
	).Gap(tokens.Space8).Align(fluidui.AlignCenter)

	return fluidui.FlexColumn(toolbar, editor, footer).
		Gap(tokens.Space8).
		Padding(tokens.Space8).
		ID("page-editor").
		WithFlex(fluidui.FlexStyle{Grow: 1, MinHeight: fluidui.Px(0)})
}

func editorStats(code, find string) string {
	lines := 0
	if code != "" {
		lines = len(strings.Split(code, "\n"))
	}
	words := len(strings.Fields(code))
	matches := 0
	if strings.TrimSpace(find) != "" {
		for _, line := range strings.Split(code, "\n") {
			if strings.Contains(line, find) {
				matches++
			}
		}
	}
	return fmt.Sprintf("Lines: %d · Words: %d · Chars: %d · %d line(s) match", lines, words, len(code), matches)
}
