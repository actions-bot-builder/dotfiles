// Renders Winc custom theme files from resolved design tokens.

package main

import (
	"bytes"
	"encoding/json"
	"fmt"
)

const (
	wincThemeName = "CommonUI Kanagawa Wave"
	wincThemeBase = "winc-night"
)

type wincTheme struct {
	Name       string     `json:"name"`
	Base       string     `json:"base"`
	Dark       bool       `json:"dark"`
	TintedTab  bool       `json:"tintedTab"`
	TintedRows bool       `json:"tintedRows"`
	Colors     wincColors `json:"colors"`
}

type wincColors struct {
	Frame      string       `json:"frame"`
	Card       string       `json:"card"`
	Popup      string       `json:"popup"`
	Text       string       `json:"text"`
	TextMuted  string       `json:"textMuted"`
	TextDim    string       `json:"textDim"`
	Accent     string       `json:"accent"`
	AccentFill string       `json:"accentFill"`
	Selection  string       `json:"selection"`
	Error      string       `json:"error"`
	Warning    string       `json:"warning"`
	Gutter     wincGutter   `json:"gutter"`
	Git        wincGit      `json:"git"`
	Diff       wincDiff     `json:"diff"`
	Syntax     wincSyntax   `json:"syntax"`
	ANSI       wincANSI     `json:"ansi"`
	Find       wincFind     `json:"find"`
	Terminal   wincTerminal `json:"terminal"`
	Editor     wincEditor   `json:"editor"`
}

type wincGutter struct {
	Normal  string `json:"normal"`
	Current string `json:"current"`
}

type wincGit struct {
	Modified  string `json:"modified"`
	Added     string `json:"added"`
	Deleted   string `json:"deleted"`
	Conflict  string `json:"conflict"`
	Untracked string `json:"untracked"`
}

type wincDiff struct {
	Modified string `json:"modified"`
	Added    string `json:"added"`
	Deleted  string `json:"deleted"`
}

type wincSyntax struct {
	Text          string `json:"text"`
	Keyword       string `json:"keyword"`
	Type          string `json:"type"`
	String        string `json:"string"`
	Number        string `json:"number"`
	Comment       string `json:"comment"`
	Function      string `json:"function"`
	Decorator     string `json:"decorator"`
	Property      string `json:"property"`
	Interpolation string `json:"interpolation"`
	Variable      string `json:"variable"`
	Parameter     string `json:"parameter"`
	Constant      string `json:"constant"`
	Namespace     string `json:"namespace"`
	Builtin       string `json:"builtin"`
	Operator      string `json:"operator"`
	Tag           string `json:"tag"`
	Attribute     string `json:"attribute"`
	Escape        string `json:"escape"`
	Macro         string `json:"macro"`
}

type wincANSI struct {
	Black         string `json:"black"`
	Red           string `json:"red"`
	Green         string `json:"green"`
	Yellow        string `json:"yellow"`
	Blue          string `json:"blue"`
	Magenta       string `json:"magenta"`
	Cyan          string `json:"cyan"`
	White         string `json:"white"`
	BrightBlack   string `json:"brightBlack"`
	BrightRed     string `json:"brightRed"`
	BrightGreen   string `json:"brightGreen"`
	BrightYellow  string `json:"brightYellow"`
	BrightBlue    string `json:"brightBlue"`
	BrightMagenta string `json:"brightMagenta"`
	BrightCyan    string `json:"brightCyan"`
	BrightWhite   string `json:"brightWhite"`
}

type wincFind struct {
	Match   string `json:"match"`
	Current string `json:"current"`
	Ruler   string `json:"ruler"`
}

type wincTerminal struct {
	Foreground string `json:"foreground"`
	Background string `json:"background"`
	Cursor     string `json:"cursor"`
	CursorText string `json:"cursorText"`
	Selection  string `json:"selection"`
}

type wincEditor struct {
	Caret             string `json:"caret"`
	CurrentLine       string `json:"currentLine"`
	SelectionInactive string `json:"selectionInactive"`
	Occurrence        string `json:"occurrence"`
	MatchBrace        string `json:"matchBrace"`
	IndentGuide       string `json:"indentGuide"`
	IndentGuideActive string `json:"indentGuideActive"`
}

type wincColorResolver struct {
	resolved *ResolvedDocument
	err      error
}

func (r *wincColorResolver) color(path string) string {
	if r.err != nil {
		return ""
	}
	c, err := zedSemanticColor(r.resolved, path)
	if err != nil {
		r.err = err
		return ""
	}
	return zedColor(c)
}

func (r *wincColorResolver) colorAlpha(path string, alphaByte int) string {
	if r.err != nil {
		return ""
	}
	c, err := zedSemanticColor(r.resolved, path)
	if err != nil {
		r.err = err
		return ""
	}
	return zedColorAlpha(c, alphaByte)
}

// RenderWincTheme emits a Winc v0.4.0 custom theme JSON from the resolved
// CommonUI Kanagawa Wave semantic color tokens.
func RenderWincTheme(resolved *ResolvedDocument) (string, error) {
	r := &wincColorResolver{resolved: resolved}

	theme := wincTheme{
		Name:       wincThemeName,
		Base:       wincThemeBase,
		Dark:       true,
		TintedTab:  true,
		TintedRows: true,
		Colors: wincColors{
			Frame:      r.color("semantic.color.surface.window"),
			Card:       r.color("semantic.color.surface.default"),
			Popup:      r.color("semantic.color.surface.combo-popup-background"),
			Text:       r.color("semantic.color.text.primary"),
			TextMuted:  r.color("semantic.color.text.secondary"),
			TextDim:    r.color("semantic.color.text.dim"),
			Accent:     r.color("semantic.color.accent.primary"),
			AccentFill: r.color("semantic.color.surface.selection"),
			Selection:  r.color("semantic.color.surface.selection"),
			Error:      r.color("semantic.color.accent.danger"),
			Warning:    r.color("semantic.color.accent.warning"),
			Gutter: wincGutter{
				Normal:  r.color("semantic.color.text.dim"),
				Current: r.color("semantic.color.text.primary"),
			},
			Git: wincGit{
				Modified:  r.color("semantic.color.accent.primary"),
				Added:     r.color("semantic.color.accent.success"),
				Deleted:   r.color("semantic.color.accent.danger"),
				Conflict:  r.color("semantic.color.accent.violet"),
				Untracked: r.color("semantic.color.accent.rose"),
			},
			Diff: wincDiff{
				Modified: r.color("semantic.color.accent.primary"),
				Added:    r.color("semantic.color.accent.success"),
				Deleted:  r.color("semantic.color.accent.danger"),
			},
			Syntax: wincSyntax{
				Text:          r.color("semantic.color.text.primary"),
				Keyword:       r.color("semantic.color.accent.warning"),
				Type:          r.color("semantic.color.accent.success"),
				String:        r.color("semantic.color.accent.danger"),
				Number:        r.color("semantic.color.accent.orange"),
				Comment:       r.color("semantic.color.text.dim"),
				Function:      r.color("semantic.color.accent.orange"),
				Decorator:     r.color("semantic.color.accent.warning"),
				Property:      r.color("semantic.color.text.accent"),
				Interpolation: r.color("semantic.color.accent.info"),
				Variable:      r.color("semantic.color.text.accent"),
				Parameter:     r.color("semantic.color.accent.violet"),
				Constant:      r.color("semantic.color.accent.orange"),
				Namespace:     r.color("semantic.color.accent.success"),
				Builtin:       r.color("semantic.color.accent.success"),
				Operator:      r.color("semantic.color.text.primary"),
				Tag:           r.color("semantic.color.accent.teal"),
				Attribute:     r.color("semantic.color.accent.teal"),
				Escape:        r.color("semantic.color.accent.info"),
				Macro:         r.color("semantic.color.accent.warning"),
			},
			ANSI: wincANSI{
				Black:         r.color("semantic.color.surface.pressed"),
				Red:           r.color("semantic.color.accent.danger"),
				Green:         r.color("semantic.color.accent.success"),
				Yellow:        r.color("semantic.color.accent.warning"),
				Blue:          r.color("semantic.color.accent.primary"),
				Magenta:       r.color("semantic.color.accent.violet"),
				Cyan:          r.color("semantic.color.accent.teal"),
				White:         r.color("semantic.color.text.secondary"),
				BrightBlack:   r.color("semantic.color.text.dim"),
				BrightRed:     r.color("semantic.color.accent.danger-hover"),
				BrightGreen:   r.color("semantic.color.accent.success-hover"),
				BrightYellow:  r.color("semantic.color.accent.warning-hover"),
				BrightBlue:    r.color("semantic.color.text.accent"),
				BrightMagenta: r.color("semantic.color.accent.rose"),
				BrightCyan:    r.color("semantic.color.accent.info"),
				BrightWhite:   r.color("semantic.color.text.primary"),
			},
			Find: wincFind{
				Match:   r.colorAlpha("semantic.color.accent.warning", 0x2e),
				Current: r.colorAlpha("semantic.color.accent.orange", 0x80),
				Ruler:   r.colorAlpha("semantic.color.accent.warning", 0xe0),
			},
			Terminal: wincTerminal{
				Foreground: r.color("semantic.color.text.primary"),
				Background: r.color("semantic.color.surface.default"),
				Cursor:     r.color("semantic.color.accent.primary"),
				CursorText: r.color("semantic.color.surface.default"),
				Selection:  r.color("semantic.color.surface.selection"),
			},
			Editor: wincEditor{
				Caret:             r.color("semantic.color.accent.primary"),
				CurrentLine:       r.color("semantic.color.surface.alternate-row"),
				SelectionInactive: r.color("semantic.color.surface.selection-inactive"),
				Occurrence:        r.color("semantic.color.surface.focused"),
				MatchBrace:        r.color("semantic.color.surface.focused"),
				IndentGuide:       r.color("semantic.color.border.subtle"),
				IndentGuideActive: r.color("semantic.color.accent.primary"),
			},
		},
	}
	if r.err != nil {
		return "", r.err
	}

	var buf bytes.Buffer
	enc := json.NewEncoder(&buf)
	enc.SetEscapeHTML(false)
	enc.SetIndent("", "  ")
	if err := enc.Encode(theme); err != nil {
		return "", err
	}
	return buf.String(), nil
}

var wincTopLevelKeys = map[string]struct{}{
	"name": {}, "base": {}, "dark": {}, "tintedTab": {}, "tintedRows": {}, "colors": {},
}

var wincCoreColorKeys = map[string]struct{}{
	"frame": {}, "card": {}, "popup": {}, "text": {}, "textMuted": {}, "textDim": {},
	"accent": {}, "accentFill": {}, "selection": {}, "error": {}, "warning": {},
}

var wincColorGroups = map[string]map[string]struct{}{
	"gutter": {
		"normal": {}, "current": {},
	},
	"git": {
		"modified": {}, "added": {}, "deleted": {}, "conflict": {}, "untracked": {},
	},
	"diff": {
		"modified": {}, "added": {}, "deleted": {},
	},
	"syntax": {
		"text": {}, "keyword": {}, "type": {}, "string": {}, "number": {}, "comment": {},
		"function": {}, "decorator": {}, "property": {}, "interpolation": {}, "variable": {},
		"parameter": {}, "constant": {}, "namespace": {}, "builtin": {}, "operator": {},
		"tag": {}, "attribute": {}, "escape": {}, "macro": {},
	},
	"ansi": {
		"black": {}, "red": {}, "green": {}, "yellow": {}, "blue": {}, "magenta": {},
		"cyan": {}, "white": {}, "brightBlack": {}, "brightRed": {}, "brightGreen": {},
		"brightYellow": {}, "brightBlue": {}, "brightMagenta": {}, "brightCyan": {},
		"brightWhite": {},
	},
	"find": {
		"match": {}, "current": {}, "ruler": {},
	},
	"terminal": {
		"foreground": {}, "background": {}, "cursor": {}, "cursorText": {}, "selection": {},
	},
	"editor": {
		"caret": {}, "currentLine": {}, "selectionInactive": {}, "occurrence": {},
		"matchBrace": {}, "indentGuide": {}, "indentGuideActive": {},
	},
}

func isWincColor(value string) bool {
	if len(value) < 4 || value[0] != '#' {
		return false
	}
	switch len(value) - 1 {
	case 3, 4, 6, 8:
	default:
		return false
	}
	for i := 1; i < len(value); i++ {
		c := value[i]
		if (c < '0' || c > '9') && (c < 'a' || c > 'f') && (c < 'A' || c > 'F') {
			return false
		}
	}
	return true
}

// ValidateWincThemeBytes checks the generated theme against the keys, value
// types, and color syntax accepted by Winc v0.4.0 custom theme files.
func ValidateWincThemeBytes(path string, data []byte) error {
	var doc any
	if err := json.Unmarshal(data, &doc); err != nil {
		return fmt.Errorf("%s: invalid JSON: %w", path, err)
	}
	root, ok := doc.(map[string]any)
	if !ok {
		return fmt.Errorf("%s: winc theme must be a JSON object", path)
	}
	for key, value := range root {
		if _, allowed := wincTopLevelKeys[key]; !allowed {
			return fmt.Errorf("%s: unknown Winc theme key %q", path, key)
		}
		switch key {
		case "name", "base":
			if _, ok := value.(string); !ok {
				return fmt.Errorf("%s: Winc theme %q must be a string", path, key)
			}
		case "dark", "tintedTab", "tintedRows":
			if _, ok := value.(bool); !ok {
				return fmt.Errorf("%s: Winc theme %q must be a boolean", path, key)
			}
		case "colors":
			colors, ok := value.(map[string]any)
			if !ok {
				return fmt.Errorf("%s: Winc theme colors must be an object", path)
			}
			for colorKey, raw := range colors {
				label := "colors." + colorKey
				if _, ok := wincCoreColorKeys[colorKey]; ok {
					text, ok := raw.(string)
					if !ok || !isWincColor(text) {
						return fmt.Errorf("%s: Winc theme %s must be a hex color", path, label)
					}
					continue
				}
				groupKeys, ok := wincColorGroups[colorKey]
				if !ok {
					return fmt.Errorf("%s: unknown Winc theme key %q", path, label)
				}
				group, ok := raw.(map[string]any)
				if !ok {
					return fmt.Errorf("%s: Winc theme %s must be an object", path, label)
				}
				for subKey, subRaw := range group {
					subLabel := label + "." + subKey
					if _, ok := groupKeys[subKey]; !ok {
						return fmt.Errorf("%s: unknown Winc theme key %q", path, subLabel)
					}
					text, ok := subRaw.(string)
					if !ok || !isWincColor(text) {
						return fmt.Errorf("%s: Winc theme %s must be a hex color", path, subLabel)
					}
				}
			}
		}
	}
	return nil
}
