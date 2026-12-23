// Renders Zed theme files from resolved design tokens.

package main

import (
	"bytes"
	"encoding/json"
	"fmt"
)

const zedTransparentColor = "#00000000"

type zedThemeFamily struct {
	Schema string     `json:"$schema"`
	Name   string     `json:"name"`
	Author string     `json:"author"`
	Themes []zedTheme `json:"themes"`
}

type zedTheme struct {
	Name       string        `json:"name"`
	Appearance string        `json:"appearance"`
	Style      zedThemeStyle `json:"style"`
}

type zedPlayerColor struct {
	Cursor     string `json:"cursor"`
	Background string `json:"background"`
	Selection  string `json:"selection"`
}

type zedHighlightStyle struct {
	Color           string `json:"color,omitempty"`
	BackgroundColor string `json:"background_color,omitempty"`
	FontStyle       string `json:"font_style,omitempty"`
	FontWeight      *int   `json:"font_weight,omitempty"`
}

type zedSyntax struct {
	Variable             zedHighlightStyle `json:"variable"`
	VariableMember       zedHighlightStyle `json:"variable.member"`
	Property             zedHighlightStyle `json:"property"`
	Punctuation          zedHighlightStyle `json:"punctuation"`
	PunctuationDelimiter zedHighlightStyle `json:"punctuation.delimiter"`
	PunctuationBracket   zedHighlightStyle `json:"punctuation.bracket"`
	Text                 zedHighlightStyle `json:"text"`
	Embedded             zedHighlightStyle `json:"embedded"`
	Comment              zedHighlightStyle `json:"comment"`
	CommentDoc           zedHighlightStyle `json:"comment.doc"`
	Keyword              zedHighlightStyle `json:"keyword"`
	KeywordControl       zedHighlightStyle `json:"keyword.control"`
	KeywordFunction      zedHighlightStyle `json:"keyword.function"`
	KeywordOperator      zedHighlightStyle `json:"keyword.operator"`
	KeywordReturn        zedHighlightStyle `json:"keyword.return"`
	String               zedHighlightStyle `json:"string"`
	StringSpecial        zedHighlightStyle `json:"string.special"`
	Type                 zedHighlightStyle `json:"type"`
	TypeBuiltin          zedHighlightStyle `json:"type.builtin"`
	Constructor          zedHighlightStyle `json:"constructor"`
	Enum                 zedHighlightStyle `json:"enum"`
	Variant              zedHighlightStyle `json:"variant"`
	Function             zedHighlightStyle `json:"function"`
	FunctionMethod       zedHighlightStyle `json:"function.method"`
	FunctionCall         zedHighlightStyle `json:"function.call"`
	FunctionBuiltin      zedHighlightStyle `json:"function.builtin"`
	Title                zedHighlightStyle `json:"title"`
	Number               zedHighlightStyle `json:"number"`
	Constant             zedHighlightStyle `json:"constant"`
	ConstantBuiltin      zedHighlightStyle `json:"constant.builtin"`
	Boolean              zedHighlightStyle `json:"boolean"`
	Operator             zedHighlightStyle `json:"operator"`
	PunctuationSpecial   zedHighlightStyle `json:"punctuation.special"`
	StringEscape         zedHighlightStyle `json:"string.escape"`
	StringRegex          zedHighlightStyle `json:"string.regex"`
	Attribute            zedHighlightStyle `json:"attribute"`
	Tag                  zedHighlightStyle `json:"tag"`
	Namespace            zedHighlightStyle `json:"namespace"`
	Module               zedHighlightStyle `json:"module"`
	VariableSpecial      zedHighlightStyle `json:"variable.special"`
	VariableBuiltin      zedHighlightStyle `json:"variable.builtin"`
	VariableParameter    zedHighlightStyle `json:"variable.parameter"`
	Label                zedHighlightStyle `json:"label"`
	Error                zedHighlightStyle `json:"error"`
	LinkText             zedHighlightStyle `json:"link_text"`
	LinkURI              zedHighlightStyle `json:"link_uri"`
}

type zedThemeStyle struct {
	Background                             string             `json:"background"`
	TitleBarBackground                     string             `json:"title_bar.background"`
	ToolbarBackground                      string             `json:"toolbar.background"`
	TabBarBackground                       string             `json:"tab_bar.background"`
	StatusBarBackground                    string             `json:"status_bar.background"`
	PanelBackground                        string             `json:"panel.background"`
	SurfaceBackground                      string             `json:"surface.background"`
	TerminalBackground                     string             `json:"terminal.background"`
	EditorBackground                       string             `json:"editor.background"`
	EditorGutterBackground                 string             `json:"editor.gutter.background"`
	TabActiveBackground                    string             `json:"tab.active_background"`
	ElevatedSurfaceBackground              string             `json:"elevated_surface.background"`
	EditorActiveLineBackground             string             `json:"editor.active_line.background"`
	TabInactiveBackground                  string             `json:"tab.inactive_background"`
	TitleBarInactiveBackground             string             `json:"title_bar.inactive_background"`
	GhostElementHover                      string             `json:"ghost_element.hover"`
	EditorHighlightedLineBackground        string             `json:"editor.highlighted_line.background"`
	EditorSubheaderBackground              string             `json:"editor.subheader.background"`
	ElementBackground                      string             `json:"element.background"`
	ElementHover                           string             `json:"element.hover"`
	ElementActive                          string             `json:"element.active"`
	GhostElementActive                     string             `json:"ghost_element.active"`
	ElementSelected                        string             `json:"element.selected"`
	ElementSelectionBackground             string             `json:"element.selection_background"`
	GhostElementSelected                   string             `json:"ghost_element.selected"`
	DropTargetBackground                   string             `json:"drop_target.background"`
	EditorDocumentHighlightWriteBackground string             `json:"editor.document_highlight.write_background"`
	EditorDocumentHighlightReadBackground  string             `json:"editor.document_highlight.read_background"`
	EditorDocumentHighlightBracketBg       string             `json:"editor.document_highlight.bracket_background"`
	SearchMatchBackground                  string             `json:"search.match_background"`
	ElementDisabled                        string             `json:"element.disabled"`
	ScrollbarTrackBackground               string             `json:"scrollbar.track.background"`
	Border                                 string             `json:"border"`
	ScrollbarThumbBackground               string             `json:"scrollbar.thumb.background"`
	BorderVariant                          string             `json:"border.variant"`
	BorderDisabled                         string             `json:"border.disabled"`
	EditorIndentGuide                      string             `json:"editor.indent_guide"`
	EditorWrapGuide                        string             `json:"editor.wrap_guide"`
	ScrollbarTrackBorder                   string             `json:"scrollbar.track.border"`
	BorderFocused                          string             `json:"border.focused"`
	BorderSelected                         string             `json:"border.selected"`
	EditorIndentGuideActive                string             `json:"editor.indent_guide_active"`
	EditorActiveWrapGuide                  string             `json:"editor.active_wrap_guide"`
	PanelFocusedBorder                     string             `json:"panel.focused_border"`
	PaneFocusedBorder                      string             `json:"pane.focused_border"`
	TextAccent                             string             `json:"text.accent"`
	IconAccent                             string             `json:"icon.accent"`
	ScrollbarThumbHoverBackground          string             `json:"scrollbar.thumb.hover_background"`
	ScrollbarThumbBorder                   string             `json:"scrollbar.thumb.border"`
	EditorInvisible                        string             `json:"editor.invisible"`
	Text                                   string             `json:"text"`
	Icon                                   string             `json:"icon"`
	EditorForeground                       string             `json:"editor.foreground"`
	TerminalForeground                     string             `json:"terminal.foreground"`
	TerminalBrightForeground               string             `json:"terminal.bright_foreground"`
	EditorActiveLineNumber                 string             `json:"editor.active_line_number"`
	TextMuted                              string             `json:"text.muted"`
	IconMuted                              string             `json:"icon.muted"`
	TextDisabled                           string             `json:"text.disabled"`
	TextPlaceholder                        string             `json:"text.placeholder"`
	IconDisabled                           string             `json:"icon.disabled"`
	IconPlaceholder                        string             `json:"icon.placeholder"`
	EditorLineNumber                       string             `json:"editor.line_number"`
	TerminalDimForeground                  string             `json:"terminal.dim_foreground"`
	BackgroundAppearance                   string             `json:"background.appearance"`
	BorderTransparent                      string             `json:"border.transparent"`
	GhostElementBackground                 string             `json:"ghost_element.background"`
	GhostElementDisabled                   string             `json:"ghost_element.disabled"`
	Created                                string             `json:"created"`
	CreatedBackground                      string             `json:"created.background"`
	CreatedBorder                          string             `json:"created.border"`
	Modified                               string             `json:"modified"`
	ModifiedBackground                     string             `json:"modified.background"`
	ModifiedBorder                         string             `json:"modified.border"`
	Deleted                                string             `json:"deleted"`
	DeletedBackground                      string             `json:"deleted.background"`
	DeletedBorder                          string             `json:"deleted.border"`
	Conflict                               string             `json:"conflict"`
	ConflictBackground                     string             `json:"conflict.background"`
	ConflictBorder                         string             `json:"conflict.border"`
	Error                                  string             `json:"error"`
	ErrorBackground                        string             `json:"error.background"`
	ErrorBorder                            string             `json:"error.border"`
	Warning                                string             `json:"warning"`
	WarningBackground                      string             `json:"warning.background"`
	WarningBorder                          string             `json:"warning.border"`
	Info                                   string             `json:"info"`
	InfoBackground                         string             `json:"info.background"`
	InfoBorder                             string             `json:"info.border"`
	Hint                                   string             `json:"hint"`
	HintBackground                         string             `json:"hint.background"`
	HintBorder                             string             `json:"hint.border"`
	Success                                string             `json:"success"`
	SuccessBackground                      string             `json:"success.background"`
	SuccessBorder                          string             `json:"success.border"`
	Ignored                                string             `json:"ignored"`
	IgnoredBackground                      string             `json:"ignored.background"`
	IgnoredBorder                          string             `json:"ignored.border"`
	Hidden                                 string             `json:"hidden"`
	HiddenBackground                       string             `json:"hidden.background"`
	HiddenBorder                           string             `json:"hidden.border"`
	Predictive                             string             `json:"predictive"`
	PredictiveBackground                   string             `json:"predictive.background"`
	PredictiveBorder                       string             `json:"predictive.border"`
	Renamed                                string             `json:"renamed"`
	RenamedBackground                      string             `json:"renamed.background"`
	RenamedBorder                          string             `json:"renamed.border"`
	Unreachable                            string             `json:"unreachable"`
	UnreachableBackground                  string             `json:"unreachable.background"`
	UnreachableBorder                      string             `json:"unreachable.border"`
	TerminalAnsiBlack                      string             `json:"terminal.ansi.black"`
	TerminalAnsiBrightBlack                string             `json:"terminal.ansi.bright_black"`
	TerminalAnsiDimBlack                   string             `json:"terminal.ansi.dim_black"`
	TerminalAnsiRed                        string             `json:"terminal.ansi.red"`
	TerminalAnsiBrightRed                  string             `json:"terminal.ansi.bright_red"`
	TerminalAnsiDimRed                     string             `json:"terminal.ansi.dim_red"`
	TerminalAnsiGreen                      string             `json:"terminal.ansi.green"`
	TerminalAnsiBrightGreen                string             `json:"terminal.ansi.bright_green"`
	TerminalAnsiDimGreen                   string             `json:"terminal.ansi.dim_green"`
	TerminalAnsiYellow                     string             `json:"terminal.ansi.yellow"`
	TerminalAnsiBrightYellow               string             `json:"terminal.ansi.bright_yellow"`
	TerminalAnsiDimYellow                  string             `json:"terminal.ansi.dim_yellow"`
	TerminalAnsiBlue                       string             `json:"terminal.ansi.blue"`
	TerminalAnsiBrightBlue                 string             `json:"terminal.ansi.bright_blue"`
	TerminalAnsiDimBlue                    string             `json:"terminal.ansi.dim_blue"`
	TerminalAnsiMagenta                    string             `json:"terminal.ansi.magenta"`
	TerminalAnsiBrightMagenta              string             `json:"terminal.ansi.bright_magenta"`
	TerminalAnsiDimMagenta                 string             `json:"terminal.ansi.dim_magenta"`
	TerminalAnsiCyan                       string             `json:"terminal.ansi.cyan"`
	TerminalAnsiBrightCyan                 string             `json:"terminal.ansi.bright_cyan"`
	TerminalAnsiDimCyan                    string             `json:"terminal.ansi.dim_cyan"`
	TerminalAnsiWhite                      string             `json:"terminal.ansi.white"`
	TerminalAnsiBrightWhite                string             `json:"terminal.ansi.bright_white"`
	TerminalAnsiDimWhite                   string             `json:"terminal.ansi.dim_white"`
	Accents                                []string           `json:"accents"`
	Players                                []zedPlayerColor `json:"players"`
	Syntax                                 zedSyntax          `json:"syntax"`
}

func zedSemanticColor(resolved *ResolvedDocument, path string) (ColorValue, error) {
	if resolved == nil {
		return ColorValue{}, fmt.Errorf("missing resolved document")
	}
	tok, ok := resolved.Tokens[path]
	if !ok {
		return ColorValue{}, fmt.Errorf("missing design token %q", path)
	}
	c, err := extractColor(tok.Value)
	if err != nil {
		return ColorValue{}, fmt.Errorf("token %q: %w", path, err)
	}
	return c, nil
}

func zedColor(c ColorValue) string {
	if c.HasAlpha {
		return fmt.Sprintf("#%02x%02x%02x%02x", c.R, c.G, c.B, c.Alpha)
	}
	return c.Hex
}

func zedColorAlpha(c ColorValue, alphaByte int) string {
	alpha := (c.Alpha*alphaByte + 127) / 255
	return fmt.Sprintf("#%02x%02x%02x%02x", c.R, c.G, c.B, alpha)
}

// RenderZedTheme emits the CommonUI Kanagawa Wave Zed theme JSON from the
// resolved semantic color tokens.
func RenderZedTheme(resolved *ResolvedDocument) (string, error) {
	colorFor := func(path string) (ColorValue, error) {
		return zedSemanticColor(resolved, path)
	}

	surfaceWindow, err := colorFor("semantic.color.surface.window")
	if err != nil {
		return "", err
	}
	surfaceDefault, err := colorFor("semantic.color.surface.default")
	if err != nil {
		return "", err
	}
	surfaceRaised, err := colorFor("semantic.color.surface.raised")
	if err != nil {
		return "", err
	}
	surfaceAltRow, err := colorFor("semantic.color.surface.alternate-row")
	if err != nil {
		return "", err
	}
	surfaceElevated, err := colorFor("semantic.color.surface.elevated")
	if err != nil {
		return "", err
	}
	surfaceButton, err := colorFor("semantic.color.surface.button")
	if err != nil {
		return "", err
	}
	surfaceInputHover, err := colorFor("semantic.color.surface.input-hover")
	if err != nil {
		return "", err
	}
	surfacePressed, err := colorFor("semantic.color.surface.pressed")
	if err != nil {
		return "", err
	}
	surfaceSelection, err := colorFor("semantic.color.surface.selection")
	if err != nil {
		return "", err
	}
	surfaceFocused, err := colorFor("semantic.color.surface.focused")
	if err != nil {
		return "", err
	}
	surfaceSelInactive, err := colorFor("semantic.color.surface.selection-inactive")
	if err != nil {
		return "", err
	}
	surfaceInput, err := colorFor("semantic.color.surface.input")
	if err != nil {
		return "", err
	}
	surfaceScrollbar, err := colorFor("semantic.color.surface.scrollbar-track")
	if err != nil {
		return "", err
	}
	surfaceSuccess, err := colorFor("semantic.color.surface.success")
	if err != nil {
		return "", err
	}
	surfaceWarning, err := colorFor("semantic.color.surface.warning")
	if err != nil {
		return "", err
	}
	surfaceError, err := colorFor("semantic.color.surface.error")
	if err != nil {
		return "", err
	}

	borderDefault, err := colorFor("semantic.color.border.default")
	if err != nil {
		return "", err
	}
	borderSubtle, err := colorFor("semantic.color.border.subtle")
	if err != nil {
		return "", err
	}
	borderActive, err := colorFor("semantic.color.border.active")
	if err != nil {
		return "", err
	}
	borderHover, err := colorFor("semantic.color.border.hover")
	if err != nil {
		return "", err
	}
	borderArtwork, err := colorFor("semantic.color.border.artwork")
	if err != nil {
		return "", err
	}

	textPrimary, err := colorFor("semantic.color.text.primary")
	if err != nil {
		return "", err
	}
	textSecondary, err := colorFor("semantic.color.text.secondary")
	if err != nil {
		return "", err
	}
	textDim, err := colorFor("semantic.color.text.dim")
	if err != nil {
		return "", err
	}
	textAccent, err := colorFor("semantic.color.text.accent")
	if err != nil {
		return "", err
	}

	accentPrimary, err := colorFor("semantic.color.accent.primary")
	if err != nil {
		return "", err
	}
	accentSuccess, err := colorFor("semantic.color.accent.success")
	if err != nil {
		return "", err
	}
	accentSuccessHover, err := colorFor("semantic.color.accent.success-hover")
	if err != nil {
		return "", err
	}
	accentWarning, err := colorFor("semantic.color.accent.warning")
	if err != nil {
		return "", err
	}
	accentWarningHover, err := colorFor("semantic.color.accent.warning-hover")
	if err != nil {
		return "", err
	}
	accentDanger, err := colorFor("semantic.color.accent.danger")
	if err != nil {
		return "", err
	}
	accentDangerHover, err := colorFor("semantic.color.accent.danger-hover")
	if err != nil {
		return "", err
	}
	accentInfo, err := colorFor("semantic.color.accent.info")
	if err != nil {
		return "", err
	}
	accentOrange, err := colorFor("semantic.color.accent.orange")
	if err != nil {
		return "", err
	}
	accentTeal, err := colorFor("semantic.color.accent.teal")
	if err != nil {
		return "", err
	}
	accentViolet, err := colorFor("semantic.color.accent.violet")
	if err != nil {
		return "", err
	}
	accentRose, err := colorFor("semantic.color.accent.rose")
	if err != nil {
		return "", err
	}

	win := zedColor(surfaceWindow)
	bg := zedColor(surfaceDefault)
	raised := zedColor(surfaceRaised)
	altRow := zedColor(surfaceAltRow)
	elevated := zedColor(surfaceElevated)
	button := zedColor(surfaceButton)
	inputHover := zedColor(surfaceInputHover)
	pressed := zedColor(surfacePressed)
	selection := zedColor(surfaceSelection)
	focused := zedColor(surfaceFocused)
	selInactive := zedColor(surfaceSelInactive)
	input := zedColor(surfaceInput)
	scrollbar := zedColor(surfaceScrollbar)
	successBg := zedColor(surfaceSuccess)
	warningBg := zedColor(surfaceWarning)
	errorBg := zedColor(surfaceError)

	bdr := zedColor(borderDefault)
	bdrSubtle := zedColor(borderSubtle)
	bdrActive := zedColor(borderActive)
	bdrHover := zedColor(borderHover)
	bdrArtwork := zedColor(borderArtwork)

	ink := zedColor(textPrimary)
	inkMuted := zedColor(textSecondary)
	inkDim := zedColor(textDim)
	inkAccent := zedColor(textAccent)

	primary := zedColor(accentPrimary)
	success := zedColor(accentSuccess)
	successHover := zedColor(accentSuccessHover)
	warning := zedColor(accentWarning)
	warningHover := zedColor(accentWarningHover)
	danger := zedColor(accentDanger)
	dangerHover := zedColor(accentDangerHover)
	info := zedColor(accentInfo)
	orange := zedColor(accentOrange)
	teal := zedColor(accentTeal)
	violet := zedColor(accentViolet)
	rose := zedColor(accentRose)

	family := zedThemeFamily{
		Schema: zedThemeSchemaID,
		Name:   "CommonUI Kanagawa",
		Author: "CommonUI",
		Themes: []zedTheme{
			{
				Name:       "CommonUI Kanagawa Wave",
				Appearance: "dark",
				Style: zedThemeStyle{
					Background:                             win,
					TitleBarBackground:                     win,
					ToolbarBackground:                      win,
					TabBarBackground:                       win,
					StatusBarBackground:                    win,
					PanelBackground:                        win,
					SurfaceBackground:                      win,
					TerminalBackground:                     win,
					EditorBackground:                       bg,
					EditorGutterBackground:                 bg,
					TabActiveBackground:                    selection,
					ElevatedSurfaceBackground:              raised,
					EditorActiveLineBackground:             altRow,
					TabInactiveBackground:                  bg,
					TitleBarInactiveBackground:             altRow,
					GhostElementHover:                      elevated,
					EditorHighlightedLineBackground:        elevated,
					EditorSubheaderBackground:              elevated,
					ElementBackground:                      button,
					ElementHover:                           inputHover,
					ElementActive:                          pressed,
					GhostElementActive:                     pressed,
					ElementSelected:                        selection,
					ElementSelectionBackground:             bdr,
					GhostElementSelected:                   selection,
					DropTargetBackground:                   selection,
					EditorDocumentHighlightWriteBackground: selection,
					EditorDocumentHighlightReadBackground:  focused,
					EditorDocumentHighlightBracketBg:       focused,
					SearchMatchBackground:                  selInactive,
					ElementDisabled:                        input,
					ScrollbarTrackBackground:               scrollbar,
					Border:                                 bdr,
					ScrollbarThumbBackground:               bdr,
					BorderVariant:                          bdrSubtle,
					BorderDisabled:                         bdrSubtle,
					EditorIndentGuide:                      bdrSubtle,
					EditorWrapGuide:                        bdrSubtle,
					ScrollbarTrackBorder:                   bdrSubtle,
					BorderFocused:                          bdrActive,
					BorderSelected:                         bdrActive,
					EditorIndentGuideActive:                primary,
					EditorActiveWrapGuide:                  primary,
					PanelFocusedBorder:                     bdrActive,
					PaneFocusedBorder:                      bdrActive,
					TextAccent:                             primary,
					IconAccent:                             primary,
					ScrollbarThumbHoverBackground:          bdrHover,
					ScrollbarThumbBorder:                   bdrArtwork,
					EditorInvisible:                        bdrArtwork,
					Text:                                   ink,
					Icon:                                   ink,
					EditorForeground:                       ink,
					TerminalForeground:                     ink,
					TerminalBrightForeground:               ink,
					EditorActiveLineNumber:                 ink,
					TextMuted:                              inkMuted,
					IconMuted:                              inkMuted,
					TextDisabled:                           inkDim,
					TextPlaceholder:                        inkDim,
					IconDisabled:                           inkDim,
					IconPlaceholder:                        inkDim,
					EditorLineNumber:                       inkDim,
					TerminalDimForeground:                  inkDim,
					BackgroundAppearance:                   "opaque",
					BorderTransparent:                      zedTransparentColor,
					GhostElementBackground:                 zedTransparentColor,
					GhostElementDisabled:                   zedTransparentColor,
					Created:                                success,
					CreatedBackground:                      successBg,
					CreatedBorder:                          success,
					Modified:                               warning,
					ModifiedBackground:                     warningBg,
					ModifiedBorder:                         warning,
					Deleted:                                danger,
					DeletedBackground:                      errorBg,
					DeletedBorder:                          danger,
					Conflict:                               orange,
					ConflictBackground:                     warningBg,
					ConflictBorder:                         orange,
					Error:                                  danger,
					ErrorBackground:                        errorBg,
					ErrorBorder:                            danger,
					Warning:                                warning,
					WarningBackground:                      warningBg,
					WarningBorder:                          warning,
					Info:                                   info,
					InfoBackground:                         focused,
					InfoBorder:                             info,
					Hint:                                   teal,
					HintBackground:                         focused,
					HintBorder:                             teal,
					Success:                                success,
					SuccessBackground:                      successBg,
					SuccessBorder:                          success,
					Ignored:                                inkDim,
					IgnoredBackground:                      bg,
					IgnoredBorder:                          inkDim,
					Hidden:                                 inkDim,
					HiddenBackground:                       bg,
					HiddenBorder:                           inkDim,
					Predictive:                             inkDim,
					PredictiveBackground:                   bg,
					PredictiveBorder:                       inkDim,
					Renamed:                                teal,
					RenamedBackground:                      successBg,
					RenamedBorder:                          teal,
					Unreachable:                            inkDim,
					UnreachableBackground:                  bg,
					UnreachableBorder:                      inkDim,
					TerminalAnsiBlack:                      pressed,
					TerminalAnsiBrightBlack:                inkDim,
					TerminalAnsiDimBlack:                   zedColorAlpha(surfacePressed, 0x99),
					TerminalAnsiRed:                        danger,
					TerminalAnsiBrightRed:                  dangerHover,
					TerminalAnsiDimRed:                     zedColorAlpha(accentDanger, 0x99),
					TerminalAnsiGreen:                      success,
					TerminalAnsiBrightGreen:                successHover,
					TerminalAnsiDimGreen:                   zedColorAlpha(accentSuccess, 0x99),
					TerminalAnsiYellow:                     warning,
					TerminalAnsiBrightYellow:               warningHover,
					TerminalAnsiDimYellow:                  zedColorAlpha(accentWarning, 0x99),
					TerminalAnsiBlue:                       primary,
					TerminalAnsiBrightBlue:                 inkAccent,
					TerminalAnsiDimBlue:                    zedColorAlpha(accentPrimary, 0x99),
					TerminalAnsiMagenta:                    violet,
					TerminalAnsiBrightMagenta:              rose,
					TerminalAnsiDimMagenta:                 zedColorAlpha(accentViolet, 0x99),
					TerminalAnsiCyan:                       teal,
					TerminalAnsiBrightCyan:                 info,
					TerminalAnsiDimCyan:                    zedColorAlpha(accentTeal, 0x99),
					TerminalAnsiWhite:                      inkMuted,
					TerminalAnsiBrightWhite:                ink,
					TerminalAnsiDimWhite:                   zedColorAlpha(textSecondary, 0x99),
					Accents: []string{
						primary,
						success,
						warning,
						violet,
						info,
						rose,
					},
					Players: []zedPlayerColor{
						{
							Cursor:     primary,
							Background: primary,
							Selection:  bdr,
						},
						{
							Cursor:     success,
							Background: success,
							Selection:  zedColorAlpha(accentSuccess, 0x40),
						},
						{
							Cursor:     violet,
							Background: violet,
							Selection:  zedColorAlpha(accentViolet, 0x40),
						},
						{
							Cursor:     orange,
							Background: orange,
							Selection:  zedColorAlpha(accentOrange, 0x40),
						},
						{
							Cursor:     info,
							Background: info,
							Selection:  zedColorAlpha(accentInfo, 0x40),
						},
						{
							Cursor:     rose,
							Background: rose,
							Selection:  zedColorAlpha(accentRose, 0x40),
						},
					},
					Syntax: zedSyntax{
						Variable:             zedHighlightStyle{Color: inkAccent},
						VariableMember:       zedHighlightStyle{Color: inkAccent},
						Property:             zedHighlightStyle{Color: inkAccent},
						Punctuation:          zedHighlightStyle{Color: ink},
						PunctuationDelimiter: zedHighlightStyle{Color: ink},
						PunctuationBracket:   zedHighlightStyle{Color: ink},
						Text:                 zedHighlightStyle{Color: ink},
						Embedded:             zedHighlightStyle{Color: ink},
						Comment:              zedHighlightStyle{Color: inkDim, FontStyle: "italic"},
						CommentDoc:           zedHighlightStyle{Color: inkDim, FontStyle: "italic"},
						Keyword:              zedHighlightStyle{Color: warning, FontStyle: "italic"},
						KeywordControl:       zedHighlightStyle{Color: warning, FontStyle: "italic"},
						KeywordFunction:      zedHighlightStyle{Color: warning, FontStyle: "italic"},
						KeywordOperator:      zedHighlightStyle{Color: warning, FontStyle: "italic"},
						KeywordReturn:        zedHighlightStyle{Color: warning, FontStyle: "italic"},
						String:               zedHighlightStyle{Color: danger},
						StringSpecial:        zedHighlightStyle{Color: danger},
						Type:                 zedHighlightStyle{Color: success},
						TypeBuiltin:          zedHighlightStyle{Color: success},
						Constructor:          zedHighlightStyle{Color: success},
						Enum:                 zedHighlightStyle{Color: success},
						Variant:              zedHighlightStyle{Color: success},
						Function:             zedHighlightStyle{Color: orange},
						FunctionMethod:       zedHighlightStyle{Color: orange},
						FunctionCall:         zedHighlightStyle{Color: orange},
						FunctionBuiltin:      zedHighlightStyle{Color: orange},
						Title:                zedHighlightStyle{Color: primary},
						Number:               zedHighlightStyle{Color: orange},
						Constant:             zedHighlightStyle{Color: orange},
						ConstantBuiltin:      zedHighlightStyle{Color: orange},
						Boolean:              zedHighlightStyle{Color: success, FontStyle: "italic"},
						Operator:             zedHighlightStyle{Color: ink},
						PunctuationSpecial:   zedHighlightStyle{Color: info},
						StringEscape:         zedHighlightStyle{Color: info},
						StringRegex:          zedHighlightStyle{Color: info},
						Attribute:            zedHighlightStyle{Color: teal},
						Tag:                  zedHighlightStyle{Color: teal},
						Namespace:            zedHighlightStyle{Color: success},
						Module:               zedHighlightStyle{Color: success},
						VariableSpecial:      zedHighlightStyle{Color: violet},
						VariableBuiltin:      zedHighlightStyle{Color: rose},
						VariableParameter:    zedHighlightStyle{Color: violet},
						Label:                zedHighlightStyle{Color: inkMuted},
						Error:                zedHighlightStyle{Color: danger},
						LinkText:             zedHighlightStyle{Color: inkAccent},
						LinkURI:              zedHighlightStyle{Color: inkAccent},
					},
				},
			},
		},
	}

	var buf bytes.Buffer
	enc := json.NewEncoder(&buf)
	enc.SetEscapeHTML(false)
	enc.SetIndent("", "  ")
	if err := enc.Encode(family); err != nil {
		return "", err
	}
	return buf.String(), nil
}
