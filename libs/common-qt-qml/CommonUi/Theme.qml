pragma Singleton

import QtQuick
import CommonUi.ThemeBridge 1.0 as ThemeBridge
import "ThemeAliases.js" as ThemeAliases
import "ThemeTypeScale.js" as ThemeTypeScale

// The QML face of the shared theme. Backed by the generated Tokens singleton
// from `libs/design-tokens`, keeping the semantic Theme.* API stable.
ThemePalette {
    readonly property var buttonVariants: ThemeBridge.NativeTheme.buttonVariants || ({})
    readonly property var runtimeMetrics: ThemeBridge.NativeTheme.metrics || ({})
    readonly property var runtimeScoreColors: ThemeBridge.NativeTheme.scoreColors || []
    readonly property bool isDevelopment: ThemeBridge.NativeTheme.developmentBuild === true
    readonly property string developmentSuffix: " (DEVELOPMENT)"

    // Appends the development marker when the QML runtime was built with
    // COMMONUI_DEV_BUILD=ON. The second argument is a test seam for exercising
    // both branches without rebuilding the plugin.
    function formatDevTitle(rawTitle, developmentOverride) {
        const title = rawTitle === undefined || rawTitle === null ? "" : String(rawTitle)
        const development = developmentOverride === undefined ? isDevelopment
                                                              : developmentOverride === true
        if (!development || title.length === 0 || title.endsWith(developmentSuffix))
            return title
        return title + developmentSuffix
    }

    function iconUrl(name) { return Qt.resolvedUrl("icons/" + name) }

    function contrast(fill) {
        const nativeTheme = ThemeBridge.NativeTheme
        const primaryContrast = colorContrastRatio(fill, text)
        const onAccentContrast = colorContrastRatio(fill, textOnAccent)
        if (nativeTheme && typeof nativeTheme.contrast === "function") {
            const nativeInk = nativeTheme.contrast(fill, text, textOnAccent)
            if (colorContrastRatio(fill, nativeInk) >= 4.5)
                return nativeInk
        }
        return primaryContrast >= onAccentContrast ? text : textOnAccent
    }

    function colorContrastRatio(fill, foreground) {
        const background = Qt.color(String(fill))
        const ink = Qt.color(String(foreground))
        const nativeTheme = ThemeBridge.NativeTheme
        if (nativeTheme && typeof nativeTheme.colorContrastRatio === "function")
            return nativeTheme.colorContrastRatio(background, ink)
        function luminance(color) {
            function linear(channel) {
                return channel <= 0.03928 ? channel / 12.92
                                          : Math.pow((channel + 0.055) / 1.055, 2.4)
            }
            return 0.2126 * linear(color.r) + 0.7152 * linear(color.g)
                    + 0.0722 * linear(color.b)
        }
        const backgroundLuminance = luminance(background)
        const inkLuminance = luminance(ink)
        return (Math.max(backgroundLuminance, inkLuminance) + 0.05)
                / (Math.min(backgroundLuminance, inkLuminance) + 0.05)
    }

    function pressedShade(fill) {
        const nativeTheme = ThemeBridge.NativeTheme
        if (nativeTheme && typeof nativeTheme.pressedShade === "function")
            return nativeTheme.pressedShade(fill)
        return Qt.darker(fill, buttonPressedShadePercent / 100)
    }

    // Older CommonUi.ThemeBridge plugins may not expose buttonVariants yet.
    // Keep controls legible while the installer reports the conflicting SDK
    // path, using the same semantic token roles as the native theme engine.
    function buttonVariantFallback(name, small) {
        const hover = small ? controlButtonCompactHover : controlButtonHover
        switch (name) {
        case "primary":
            return { rest: accent, hover: accentHover, ink: contrast(accent) }
        case "accent":
            return { rest: focused, hover: selection, ink: contrast(focused) }
        case "success":
            return { rest: success, hover: successHover, ink: contrast(success) }
        case "warning":
            return { rest: warning, hover: warningHover, ink: contrast(warning) }
        case "danger":
            return { rest: danger, hover: dangerHover, ink: contrast(danger) }
        case "muted":
            return { rest: raised, hover: selectionInactive, ink: contrast(raised) }
        case "flat":
            return { rest: "transparent", hover: "transparent", ink: text }
        case "compact":
        case "default":
        default:
            return { rest: controlButtonRest, hover: hover, ink: contrast(controlButtonRest) }
        }
    }

    function buttonVariantColors(name, small, nativeVariants) {
        if (nativeVariants === undefined)
            nativeVariants = buttonVariants
        const nativeColors = nativeVariants ? nativeVariants[name] : null
        if (nativeColors && nativeColors.rest !== undefined
                && nativeColors.hover !== undefined && nativeColors.ink !== undefined) {
            const contrastFill = name === "flat" ? window : nativeColors.rest
            if (colorContrastRatio(contrastFill, nativeColors.ink) >= 4.5)
                return nativeColors
        }
        return buttonVariantFallback(name, small)
    }

    function buttonFill(enabled, checked, rest, hoverColor, hovered, pressed) {
        const nativeTheme = ThemeBridge.NativeTheme
        if (typeof nativeTheme.buttonFill === "function") {
            return nativeTheme.buttonFill(enabled, checked, rest, hoverColor, controlButtonDisabled,
                                          controlButtonSelected, controlButtonSelectedHover,
                                          hovered, pressed)
        }
        if (!enabled)
            return controlButtonDisabled
        if (checked)
            return hovered ? controlButtonSelectedHover : controlButtonSelected
        return pressed ? pressedShade(rest) : (hovered ? hoverColor : rest)
    }

    function configuredMetric(name, fallback) {
        const value = runtimeMetrics[name]
        return value === undefined ? fallback : Number(value)
    }

    readonly property color inputFocus: Tokens.colorSurfacePressed
    readonly property color borderActive: configuredColor("accent", Tokens.colorBorderActive)
    readonly property color meter: border
    // Table faces: page code reads these through Theme, never through Tokens,
    // so runtime theme.json overrides and scaling stay authoritative.
    readonly property color tableHeaderBg: controlTableHeaderBg
    readonly property color tableHeaderBorder: controlTableHeaderBorder
    readonly property color tableRowAlternateBg: controlTableRowOdd
    readonly property int tableHeaderHeight: Tokens.tableHeaderHeight
    readonly property int tableCellInsetHorizontal: Tokens.tableCellInsetHorizontal
    // Tinted panels behind warning/success ink.
    readonly property color successSurface: Tokens.colorSurfaceSuccess
    readonly property color warningSurface: Tokens.colorSurfaceWarning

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
    readonly property int fontWeight: Font.DemiBold
    readonly property int xxsFontSize: ThemeTypeScale.fontSize(fontSize, ThemeTypeScale.Xxs)
    readonly property int xsFontSize: ThemeTypeScale.fontSize(fontSize, ThemeTypeScale.Xs)
    readonly property int smallFontSize: xsFontSize
    readonly property int smFontSize: ThemeTypeScale.fontSize(fontSize, ThemeTypeScale.Sm)
    readonly property int mdFontSize: ThemeTypeScale.fontSize(fontSize, ThemeTypeScale.Md)
    readonly property int titleFontSize: fontSize + 2
    readonly property int lgFontSize: ThemeTypeScale.fontSize(fontSize, ThemeTypeScale.Lg)
    readonly property int xlFontSize: ThemeTypeScale.fontSize(fontSize, ThemeTypeScale.Xl)
    readonly property int xxlFontSize: ThemeTypeScale.fontSize(fontSize, ThemeTypeScale.Xxl)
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
        const colors = tokenColors()
        const metrics = [
            ["@tag-tint-amount", "0.30"],
            ["@radius-lg", String(radius + 1) + "px"],
            ["@radius-sm", String(Math.max(0, radius - 1)) + "px"],
            ["@radius-xs", String(Math.max(0, radius - 2)) + "px"],
            ["@radius", String(radius) + "px"],
            ["@control-height", String(Math.max(16, controlHeight)) + "px"],
            ["@control-content-height", String(Math.max(8, controlHeight - 4)) + "px"],
            ["@space-2", String(space2) + "px"],
            ["@space-4", String(space4) + "px"],
            ["@space-8", String(space8) + "px"],
            ["@space-12", String(space12) + "px"],
            ["@space-16", String(space16) + "px"],
            ["@space-24", String(space24) + "px"],
            ["@space-32", String(space32) + "px"],
            ["@space-48", String(space48) + "px"]
        ].concat(ThemeTypeScale.metricTokens(fontSize))

        const allTokens = colors.concat(metrics)
        allTokens.sort((left, right) => right[0].length - left[0].length)
        for (let index = 0; index < allTokens.length; ++index) {
            const token = allTokens[index]
            output = output.split(token[0]).join(String(token[1]))
        }
        return output
    }

    function scoreColor(score) {
        if (typeof ThemeBridge.NativeTheme.scoreColor === "function") {
            // Track the reload notification before calling the shared evaluator.
            const stops = runtimeScoreColors
            return ThemeBridge.NativeTheme.scoreColor(Number(score), elevated)
        }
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
        if (score < Tokens.badgeScoreThresholdDecent)
            return scoreLow
        if (score < Tokens.badgeScoreThresholdMid)
            return scoreMid
        if (score < Tokens.badgeScoreThresholdHigh)
            return scoreGood
        if (score < Tokens.badgeScoreThresholdExcellent)
            return scoreHigh
        if (score < Tokens.badgeScoreThresholdExceptional)
            return scoreExcellent
        return scoreExceptional
    }
}
