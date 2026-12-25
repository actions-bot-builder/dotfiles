package ui

import (
	"fmt"
	"strings"

	"github.com/actions-bot-builder/dotfiles/style-debugger-wails-fluidui/internal/tokens"
	"github.com/wailsapp/wails/v3/pkg/fluidui"
	"github.com/wailsapp/wails/v3/pkg/fluidui/syntax"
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
	"Go": goSampleCode,
	"JSON": `{
  "application": "style-debugger",
  "version": "2.0.0",
  "enabled": true
}`,
	"JavaScript": `const gallery = { name: "Style Debugger", rows: 42 };

function sample(limit) {
  return gallery.rows.slice(0, limit);
}`,
	"TypeScript": `type Gallery = { name: string; rows: number };

const gallery: Gallery = { name: "Style Debugger", rows: 42 };
export const sample = (limit: number) => gallery.rows.slice(0, limit);`,
	"Python": `#!/usr/bin/env python3
import json

def main():
    print(json.dumps({"status": "ok", "count": 42}))`,
	"Shell": `#!/usr/bin/env bash
set -euo pipefail

app="style-debugger"
printf 'starting %s\n' "$app"`,
	"SQL": `SELECT title, rating
FROM gallery_items
WHERE rating >= 8
ORDER BY rating DESC;`,
}

var languageSyntax = map[string]syntax.Language{
	"Go":         syntax.Go,
	"JSON":       syntax.JSON,
	"JavaScript": syntax.JavaScript,
	"TypeScript": syntax.TypeScript,
	"Python":     syntax.Python,
	"Shell":      syntax.Shell,
	"SQL":        syntax.SQL,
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
	updateLanguage := func(lang string) {
		language.Set(lang)
		if sample, ok := languageSamples[lang]; ok {
			code.Set(sample)
			updateStats()
		}
		if sh.ui != nil {
			if editor, ok := sh.ui.Lookup("code-editor"); ok {
				editor.Syntax = languageSyntax[lang]
			}
		}
		sh.invalidate()
	}

	toolbar := fluidui.FlexRow(
		fluidui.NewSelect(fluidui.SelectProps{
			Value: "Go",
			Options: []fluidui.SelectOption{
				{Value: "Go", Label: "Go"},
				{Value: "JSON", Label: "JSON"},
				{Value: "JavaScript", Label: "JavaScript"},
				{Value: "TypeScript", Label: "TypeScript"},
				{Value: "Python", Label: "Python"},
				{Value: "Shell", Label: "Shell"},
				{Value: "SQL", Label: "SQL"},
			},
			OnChange: updateLanguage,
		}).ID("editor-language").WithFlex(fluidui.FlexStyle{Width: fluidui.Px(130), NoShrink: true}),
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
		qLineEdit(fluidui.NewInput(fluidui.InputProps{
			Placeholder: "Find in file…",
			OnChange: func(v string) {
				find.Set(v)
				updateStats()
			},
		}).ID("editor-find")).Grow(1),
		qLineEdit(fluidui.NewInput(fluidui.InputProps{
			Placeholder: "Replace with…",
			OnChange:    func(v string) { replace.Set(v) },
		}).ID("editor-replace")).Grow(1),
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

	editor := qCodeEditor(fluidui.NewTextarea(fluidui.TextareaProps{
		Value:       code.Get(),
		LineNumbers: true,
		OnChange: func(v string) {
			code.Set(v)
			updateStats()
		},
	}).BindValue(code)).
		ID("code-editor").
		WithSyntax(languageSyntax[language.Get()]).
		WithFontFamily(fluidui.MonospaceFont).
		FontSize(tokens.GeometryCodeFontPx).
		WithFlex(fluidui.FlexStyle{
			Width:     fluidui.Percent(100),
			Height:    fluidui.Percent(100),
			Grow:      1,
			MinHeight: fluidui.Px(340),
		})

	whitespaceOverlay := fluidui.NewCustom(func(r *fluidui.Renderer, bounds fluidui.Rect) {
		widget := fluidui.Widget{
			Bounds:      bounds,
			Text:        code.Get(),
			Size:        tokens.GeometryCodeFontPx,
			LineNumbers: true,
		}
		selectionStart, selectionEnd := 0, 0
		if sh.ui != nil {
			selectionStart, selectionEnd, _ = sh.ui.Selection("code-editor")
			if selectionStart > selectionEnd {
				selectionStart, selectionEnd = selectionEnd, selectionStart
			}
		}
		paintCodeWhitespaceMarkers(r, &widget, selectionStart, selectionEnd)
		if sh.ui != nil && sh.ui.Focused() == "code-editor" {
			if caret, ok := sh.ui.CaretBounds("code-editor"); ok {
				r.Fill(caret, 0, r.Theme.Foreground)
			}
		}
	}).ID("code-editor-whitespace").
		Order(1).
		Absolute(fluidui.Px(0), fluidui.Px(0), fluidui.Px(0), fluidui.Px(0))
	if whitespaceOverlay.Widget != nil {
		whitespaceOverlay.Widget.Inert = true
	}

	editorLayer := fluidui.FlexColumn(editor, whitespaceOverlay).
		ID("code-editor-layer").
		WithFlex(fluidui.FlexStyle{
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

	return fluidui.FlexColumn(toolbar, editorLayer, footer).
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
