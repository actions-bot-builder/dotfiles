pragma Singleton

import QtQuick

// The QML face of the shared theme. Backed by the generated Tokens singleton
// from `apps/libs/design-tokens`, keeping the semantic Theme.* API stable.
QtObject {
    // Surfaces: reach for a role name, not a hex value, from page code.
    readonly property color window: Tokens.colorSurfaceWindow
    readonly property color surface: Tokens.colorSurfaceDefault
    readonly property color alternate: Tokens.colorSurfaceAlternateRow
    readonly property color elevated: Tokens.colorSurfaceElevated
    readonly property color raised: Tokens.colorSurfaceRaised
    readonly property color pressed: Tokens.colorSurfacePressed
    readonly property color button: Tokens.colorSurfaceButton
    readonly property color focused: Tokens.colorSurfaceFocused
    readonly property color selection: Tokens.colorSurfaceSelection
    readonly property color selectionHover: Tokens.colorSurfaceSelectionHover
    readonly property color selectionToggledHover: Tokens.colorSurfaceSelectionToggledHover
    readonly property color selectionInactive: Tokens.colorSurfaceSelectionInactive
    readonly property color diskUsage: Tokens.colorSurfaceDiskUsage
    // Translucent band painted over a row's own fill, so it stays readable
    // over status colours and alternate rows.
    readonly property color rowHover: Tokens.colorSurfaceRowHover
    readonly property color comboPopup: Tokens.colorSurfaceComboPopup
    readonly property color comboPopupBackground: Tokens.colorSurfaceComboPopupBackground
    readonly property color scrollbarTrack: Tokens.colorSurfaceScrollbarTrack

    // Inputs have their own idle/hover/focused fill, distinct from buttons.
    readonly property color inputSurface: Tokens.colorSurfaceInput
    readonly property color inputIdle: Tokens.colorSurfaceInputIdle
    readonly property color inputHover: Tokens.colorSurfaceInputHover
    readonly property color inputFocus: Tokens.colorSurfacePressed

    // Borders
    readonly property color border: Tokens.colorBorderDefault
    readonly property color borderSubtle: Tokens.colorBorderSubtle
    readonly property color borderHover: Tokens.colorBorderHover
    readonly property color borderActive: Tokens.colorBorderActive
    readonly property color tableHeaderSeparator: Tokens.colorBorderTableHeaderSeparator
    // Table faces: page code reads these through Theme, never through Tokens,
    // so runtime theme.json overrides and scaling stay authoritative.
    readonly property color tableHeaderBg: Tokens.tableHeaderBg
    readonly property color tableHeaderBorder: Tokens.tableHeaderBorder
    readonly property color tableRowAlternateBg: Tokens.tableRowAlternateBg
    readonly property int tableHeaderHeight: Tokens.tableHeaderHeight
    readonly property int tableCellInsetHorizontal: Tokens.tableCellInsetHorizontal
    readonly property color paneTabBorder: Tokens.colorBorderPaneTab
    readonly property color artworkBorder: Tokens.colorBorderArtwork

    // Ink
    readonly property color text: Tokens.colorTextPrimary
    readonly property color muted: Tokens.colorTextSecondary
    readonly property color dimText: Tokens.colorTextDim
    readonly property color accentText: Tokens.colorTextAccent
    // Ink for text drawn on a pastel accent fill.
    readonly property color textOnAccent: Tokens.colorTextOnAccent

    // Accents
    readonly property color accent: Tokens.colorAccentPrimary
    readonly property color accentHover: Tokens.colorAccentHover
    readonly property color success: Tokens.colorAccentSuccess
    readonly property color successHover: Tokens.colorAccentSuccessHover
    readonly property color successDeep: Tokens.colorAccentSuccessDeep
    readonly property color successDeepHover: Tokens.colorAccentSuccessDeepHover
    readonly property color warning: Tokens.colorAccentWarning
    readonly property color warningHover: Tokens.colorAccentWarningHover
    readonly property color warningBorder: Tokens.colorBorderWarning
    readonly property color danger: Tokens.colorAccentDanger
    readonly property color dangerHover: Tokens.colorAccentDangerHover
    readonly property color dangerSurface: Tokens.colorSurfaceError
    readonly property color errorText: Tokens.colorTextError
    readonly property color info: Tokens.colorAccentInfo
    readonly property color orange: Tokens.colorAccentOrange
    readonly property color teal: Tokens.colorAccentTeal
    readonly property color violet: Tokens.colorAccentViolet
    readonly property color violetDeep: Tokens.colorAccentVioletDeep
    readonly property color rose: Tokens.colorAccentRose
    readonly property color meter: Tokens.colorBorderDefault

    // Tinted panels behind warning/success ink.
    readonly property color successSurface: Tokens.colorSurfaceSuccess
    readonly property color warningSurface: Tokens.colorSurfaceWarning

    // Score bands shared by the rating badges.
    readonly property color scoreHigh: Tokens.colorScoreHigh
    readonly property color scoreExcellent: Tokens.colorScoreExcellent
    readonly property color scoreExceptional: Tokens.colorScoreExceptional
    readonly property color scoreExcellentInk: Tokens.colorScoreExcellentInk

    readonly property color scrollbarHandle: Tokens.scrollbarHandleColor
    readonly property color scrollbarHandleHover: Tokens.scrollbarHandleHoverColor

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
    readonly property int radius: Tokens.geometryRadiusBase
    readonly property int smallRadius: Tokens.geometryRadiusSm
    readonly property int xsRadius: Tokens.geometryRadiusXs
    readonly property int cardRadius: Tokens.geometryRadiusCard
    readonly property int lgRadius: Tokens.radiusXl

    // Metrics
    readonly property int controlHeight: Tokens.geometryControlHeightPx
    readonly property int borderWidth: Tokens.geometryBorderWidth
    // Card accent stripe width, shared by Card and the panels that indent
    // their content around it.
    readonly property int cardAccentStripeWidth: Tokens.cardAccentStripeWidth
    // List row heights, so a hand-built table row matches the list delegate.
    readonly property int listRowHeightCompact: Tokens.listRowHeightCompact
    readonly property int listRowHeightMedium: Tokens.listRowHeightMedium
    readonly property int listRowHeightDefault: Tokens.listRowHeightDefault
    readonly property int controlContentHeight: Tokens.space16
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
    readonly property int xxsFontSize: Tokens.fontSize2xs
    readonly property int xsFontSize: Tokens.fontSizeXs
    readonly property int smallFontSize: Tokens.fontSizeXs
    readonly property int smFontSize: Tokens.fontSizeSm
    readonly property int fontSize: Tokens.fontSizeBase
    readonly property int mdFontSize: Tokens.fontSizeMd
    readonly property int titleFontSize: Tokens.fontSizeTitle
    readonly property int lgFontSize: Tokens.fontSizeLg
    readonly property int xlFontSize: Tokens.fontSizeXl
    readonly property int xxlFontSize: Tokens.fontSize2xl
}
