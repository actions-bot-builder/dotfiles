pragma Singleton

import QtQuick
import CommonUi.ThemeBridge 1.0 as ThemeBridge
import "ThemeAliases.js" as ThemeAliases

// The QML face of the shared theme. Backed by the generated Tokens singleton
// from `libs/design-tokens`, keeping the semantic Theme.* API stable.
QtObject {
    readonly property var runtimeColors: ThemeBridge.NativeTheme.colors
    readonly property var runtimeMetrics: ThemeBridge.NativeTheme.metrics
    readonly property var runtimeScoreColors: ThemeBridge.NativeTheme.scoreColors

    function configuredColor(name, fallback) {
        const value = runtimeColors[name]
        return value === undefined ? fallback : value
    }

    function configuredMetric(name, fallback) {
        const value = runtimeMetrics[name]
        return value === undefined ? fallback : Number(value)
    }

    // Surfaces: reach for a role name, not a hex value, from page code.
    readonly property color window: configuredColor("window", Tokens.colorSurfaceWindow)
    readonly property color surface: configuredColor("surface", Tokens.colorSurfaceDefault)
    readonly property color alternate: configuredColor("alternate-row", Tokens.colorSurfaceAlternateRow)
    readonly property color elevated: configuredColor("elevated", Tokens.colorSurfaceElevated)
    readonly property color raised: configuredColor("raised", Tokens.colorSurfaceRaised)
    readonly property color pressed: configuredColor("pressed", Tokens.colorSurfacePressed)
    readonly property color button: Tokens.colorSurfaceButton
    readonly property color focused: configuredColor("focused", Tokens.colorSurfaceFocused)
    readonly property color selection: configuredColor("selection", Tokens.colorSurfaceSelection)
    readonly property color selectionHover: configuredColor("selection-hover", Tokens.colorSurfaceSelectionHover)
    readonly property color selectionToggledHover: configuredColor("selection-toggled-hover", Tokens.colorSurfaceSelectionToggledHover)
    readonly property color selectionInactive: configuredColor("selection-inactive", Tokens.colorSurfaceSelectionInactive)
    readonly property color diskUsage: configuredColor("disk-usage", Tokens.colorSurfaceDiskUsage)
    // Translucent band painted over a row's own fill, so it stays readable
    // over status colours and alternate rows.
    readonly property color rowHover: configuredColor("row-hover", Tokens.colorSurfaceRowHover)
    readonly property color comboPopup: configuredColor("combo-popup-surface", Tokens.colorSurfaceComboPopup)
    readonly property color comboPopupBackground: configuredColor("combo-popup-background", Tokens.colorSurfaceComboPopupBackground)
    readonly property color scrollbarTrack: Tokens.colorSurfaceScrollbarTrack

    // Inputs have their own idle/hover/focused fill, distinct from buttons.
    readonly property color inputSurface: configuredColor("input-surface", Tokens.colorSurfaceInput)
    readonly property color inputIdle: Tokens.colorSurfaceInputIdle
    readonly property color inputHover: Tokens.colorSurfaceInputHover
    readonly property color inputFocus: Tokens.colorSurfacePressed

    // Borders
    readonly property color border: configuredColor("border", Tokens.colorBorderDefault)
    readonly property color borderSubtle: configuredColor("border-subtle", Tokens.colorBorderSubtle)
    readonly property color borderHover: configuredColor("border-hover", Tokens.colorBorderHover)
    readonly property color borderActive: configuredColor("accent", Tokens.colorBorderActive)
    readonly property color tableHeaderSeparator: Tokens.colorBorderTableHeaderSeparator
    // Table faces: page code reads these through Theme, never through Tokens,
    // so runtime theme.json overrides and scaling stay authoritative.
    readonly property color tableHeaderBg: configuredColor("elevated", Tokens.tableHeaderBg)
    readonly property color tableHeaderBorder: configuredColor("border-subtle", Tokens.tableHeaderBorder)
    readonly property color tableRowAlternateBg: configuredColor("alternate-row", Tokens.tableRowAlternateBg)
    readonly property int tableHeaderHeight: Tokens.tableHeaderHeight
    readonly property int tableCellInsetHorizontal: Tokens.tableCellInsetHorizontal
    readonly property color paneTabBorder: Tokens.colorBorderPaneTab
    readonly property color artworkBorder: Tokens.colorBorderArtwork

    // Ink
    readonly property color text: configuredColor("text", Tokens.colorTextPrimary)
    readonly property color muted: configuredColor("muted", Tokens.colorTextSecondary)
    readonly property color dimText: configuredColor("dim", Tokens.colorTextDim)
    readonly property color accentText: configuredColor("accent-text", Tokens.colorTextAccent)
    // Ink for text drawn on a pastel accent fill.
    readonly property color textOnAccent: configuredColor("on-accent", Tokens.colorTextOnAccent)

    // Accents
    readonly property color accent: configuredColor("accent", Tokens.colorAccentPrimary)
    readonly property color accentHover: configuredColor("border-hover", Tokens.colorAccentHover)
    readonly property color success: configuredColor("success", Tokens.colorAccentSuccess)
    readonly property color successHover: configuredColor("success-hover", Tokens.colorAccentSuccessHover)
    readonly property color successDeep: configuredColor("success-deep", Tokens.colorAccentSuccessDeep)
    readonly property color successDeepHover: configuredColor("success-deep-hover", Tokens.colorAccentSuccessDeepHover)
    readonly property color warning: configuredColor("warning", Tokens.colorAccentWarning)
    readonly property color warningHover: configuredColor("warning-hover", Tokens.colorAccentWarningHover)
    readonly property color warningBorder: configuredColor("warning-border", Tokens.colorBorderWarning)
    readonly property color danger: configuredColor("danger", Tokens.colorAccentDanger)
    readonly property color dangerHover: configuredColor("danger-hover", Tokens.colorAccentDangerHover)
    readonly property color dangerSurface: configuredColor("error-surface", Tokens.colorSurfaceError)
    readonly property color errorText: configuredColor("danger-hover", Tokens.colorTextError)
    readonly property color info: configuredColor("cyan", Tokens.colorAccentInfo)
    readonly property color orange: configuredColor("orange", Tokens.colorAccentOrange)
    readonly property color teal: configuredColor("teal", Tokens.colorAccentTeal)
    readonly property color violet: configuredColor("violet", Tokens.colorAccentViolet)
    readonly property color violetDeep: configuredColor("violet-deep", Tokens.colorAccentVioletDeep)
    readonly property color rose: configuredColor("rose", Tokens.colorAccentRose)
    readonly property color meter: configuredColor("border", Tokens.colorBorderDefault)

    // Tinted panels behind warning/success ink.
    readonly property color successSurface: Tokens.colorSurfaceSuccess
    readonly property color warningSurface: Tokens.colorSurfaceWarning

    // Score bands shared by the rating badges.
    readonly property color scoreHigh: Tokens.colorScoreHigh
    readonly property color scoreExcellent: Tokens.colorScoreExcellent
    readonly property color scoreExceptional: Tokens.colorScoreExceptional
    readonly property color scoreExcellentInk: configuredColor("score-excellent-ink", Tokens.colorScoreExcellentInk)

    readonly property color scrollbarHandle: configuredColor("border", Tokens.scrollbarHandleColor)
    readonly property color scrollbarHandleHover: configuredColor("border-hover", Tokens.scrollbarHandleHoverColor)

    // Typography. The font stack matches the C++ apps' bundled UI font.
    readonly property string fontFamily: {
        const families = Qt.fontFamilies()
        for (let i = 0; i < Tokens.fontFamilySans.length; ++i) {
            if (families.indexOf(Tokens.fontFamilySans[i]) !== -1)
                return Tokens.fontFamilySans[i]
        }
        return Tokens.fontFamilySans[Tokens.fontFamilySans.length - 1]
    }
    readonly property string monoFontFamily: {
        const families = Qt.fontFamilies()
        for (let i = 0; i < Tokens.fontFamilyMono.length; ++i) {
            if (families.indexOf(Tokens.fontFamilyMono[i]) !== -1)
                return Tokens.fontFamilyMono[i]
        }
        return Tokens.fontFamilyMono[Tokens.fontFamilyMono.length - 1]
    }

    // Radii: `radius` is the shared corner, the rest derive from it.
    readonly property int radius: configuredMetric("corner_radius_px", Tokens.geometryRadiusBase)
    readonly property int smallRadius: Math.max(0, radius - 1)
    readonly property int xsRadius: Math.max(0, radius - 2)
    readonly property int cardRadius: Tokens.geometryRadiusCard
    readonly property int lgRadius: radius + 1

    // Metrics
    readonly property int controlHeight: configuredMetric("control_height_px", Tokens.geometryControlHeightPx)
    readonly property int borderWidth: Tokens.geometryBorderWidth
    // Card accent stripe width, shared by Card and the panels that indent
    // their content around it.
    readonly property int cardAccentStripeWidth: Tokens.cardAccentStripeWidth
    // List row heights, so a hand-built table row matches the list delegate.
    readonly property int listRowHeightCompact: Tokens.listRowHeightCompact
    readonly property int listRowHeightMedium: Tokens.listRowHeightMedium
    readonly property int listRowHeightDefault: Tokens.listRowHeightDefault
    readonly property int controlContentHeight: Math.max(8, controlHeight - 4)
    readonly property int padding: Tokens.space12
    readonly property int smallPadding: Tokens.space8
    readonly property int spacing: Tokens.space8
    readonly property int tightSpacing: Tokens.space4

    // Spacing scale, named after the stylesheet's `@space-*` tokens.
    readonly property int space2: Tokens.space2
    readonly property int space4: Tokens.space4
    readonly property int space6: Tokens.space6
    readonly property int space8: Tokens.space8
    readonly property int space12: Tokens.space12
    readonly property int space16: Tokens.space16
    readonly property int space24: Tokens.space24
    readonly property int space32: Tokens.space32
    readonly property int space48: Tokens.space48

    // Type scale
    readonly property int fontSize: configuredMetric("base_font_px", Tokens.geometryBaseFontPx)
    readonly property int xxsFontSize: Math.max(9, fontSize - 3)
    readonly property int xsFontSize: Math.max(9, fontSize - 2)
    readonly property int smallFontSize: xsFontSize
    readonly property int smFontSize: Math.max(9, fontSize - 1)
    readonly property int mdFontSize: fontSize + 1
    readonly property int titleFontSize: fontSize + 2
    readonly property int lgFontSize: fontSize + 3
    readonly property int xlFontSize: fontSize + 7
    readonly property int xxlFontSize: fontSize + 11
    readonly property int hintIndent: configuredMetric("hint_indent_px", Tokens.geometryHintIndentPx)
    readonly property int codeFontSize: configuredMetric("code_font_px", Tokens.geometryCodeFontPx)
    readonly property int tableRowHeight: configuredMetric("table_row_height_px", Tokens.geometryTableRowHeightPx)

    // Expand semantic palette tokens in user-authored help HTML. Keeping this
    // resolver beside the live palette prevents individual popovers from
    // carrying their own token-to-theme map.
    function resolveTokens(source) {
        let output = String(source || "")
        const aliases = Object.keys(ThemeAliases.aliases)
        aliases.sort((left, right) => right.length - left.length)
        for (let index = 0; index < aliases.length; ++index) {
            const alias = aliases[index]
            const expression = new RegExp(alias + "(?![a-z0-9-])", "g")
            output = output.replace(expression, ThemeAliases.canonicalToken(alias))
        }
        const colors = [
            ["@window", window],
            ["@scrollbar-track", scrollbarTrack],
            ["@surface", surface],
            ["@combo-popup-surface", comboPopup],
            ["@combo-popup-background", comboPopupBackground],
            ["@alternate-row", alternate],
            ["@input-surface", inputSurface],
            ["@input-idle-surface", inputIdle],
            ["@input-hover-surface", inputHover],
            ["@button-surface", button],
            ["@elevated", elevated],
            ["@raised", raised],
            ["@pressed", pressed],
            ["@focused", focused],
            ["@selection-hover", selectionHover],
            ["@selection-toggled-hover", selectionToggledHover],
            ["@selection-inactive", selectionInactive],
            ["@disk-usage", diskUsage],
            ["@row-hover", rowHover],
            ["@selection", selection],
            ["@border-subtle", borderSubtle],
            ["@border-hover", borderHover],
            ["@border", border],
            ["@table-header-separator", tableHeaderSeparator],
            ["@pane-tab-border", paneTabBorder],
            ["@artwork-border", artworkBorder],
            ["@accent-hover", accentHover],
            ["@accent-text", accentText],
            ["@accent", accent],
            ["@text", text],
            ["@muted", muted],
            ["@dim", dimText],
            ["@on-accent", textOnAccent],
            ["@success-hover", successHover],
            ["@success-deep-hover", successDeepHover],
            ["@success-deep", successDeep],
            ["@success", success],
            ["@danger-hover", dangerHover],
            ["@danger", danger],
            ["@warning-hover", warningHover],
            ["@warning-border", warningBorder],
            ["@warning", warning],
            ["@orange", orange],
            ["@cyan", info],
            ["@teal", teal],
            ["@violet-deep", violetDeep],
            ["@violet", violet],
            ["@rose", rose],
            ["@score-high", scoreHigh],
            ["@score-excellent", scoreExcellent],
            ["@score-exceptional", scoreExceptional],
            ["@score-excellent-ink", scoreExcellentInk],
            ["@error-text", errorText],
            ["@error-surface", dangerSurface]
        ]
        const metrics = [
            ["@tag-tint-amount", "0.30"],
            ["@radius-lg", String(radius + 1) + "px"],
            ["@radius-sm", String(Math.max(0, radius - 1)) + "px"],
            ["@radius-xs", String(Math.max(0, radius - 2)) + "px"],
            ["@radius", String(radius) + "px"],
            ["@control-height", String(Math.max(16, controlHeight)) + "px"],
            ["@control-content-height", String(Math.max(8, controlHeight - 4)) + "px"],
            ["@font-2xs", String(Math.max(9, fontSize - 3)) + "px"],
            ["@font-xs", String(Math.max(9, fontSize - 2)) + "px"],
            ["@font-sm", String(Math.max(9, fontSize - 1)) + "px"],
            ["@font-base", String(fontSize) + "px"],
            ["@font-md", String(fontSize + 1) + "px"],
            ["@font-lg", String(fontSize + 3) + "px"],
            ["@font-xl", String(fontSize + 7) + "px"],
            ["@font-2xl", String(fontSize + 11) + "px"],
            ["@space-2", String(space2) + "px"],
            ["@space-4", String(space4) + "px"],
            ["@space-8", String(space8) + "px"],
            ["@space-12", String(space12) + "px"],
            ["@space-16", String(space16) + "px"],
            ["@space-24", String(space24) + "px"],
            ["@space-32", String(space32) + "px"],
            ["@space-48", String(space48) + "px"]
        ]

        const allTokens = colors.concat(metrics)
        allTokens.sort((left, right) => right[0].length - left[0].length)
        for (let index = 0; index < allTokens.length; ++index) {
            const token = allTokens[index]
            output = output.split(token[0]).join(String(token[1]))
        }
        return output
    }

    function scoreColor(score) {
        if (!(score > 0))
            return elevated
        if (runtimeScoreColors.length > 0) {
            if (score <= Number(runtimeScoreColors[0].threshold))
                return runtimeScoreColors[0].color
            for (let index = 1; index < runtimeScoreColors.length; ++index) {
                if (score < Number(runtimeScoreColors[index].threshold))
                    return runtimeScoreColors[index - 1].color
            }
            return runtimeScoreColors[runtimeScoreColors.length - 1].color
        }
        if (score < Tokens.badgeScoreThresholdMid)
            return danger
        if (score < Tokens.badgeScoreThresholdHigh)
            return orange
        if (score < Tokens.badgeScoreThresholdExcellent)
            return scoreHigh
        if (score < Tokens.badgeScoreThresholdExceptional)
            return scoreExcellent
        return scoreExceptional
    }
}
