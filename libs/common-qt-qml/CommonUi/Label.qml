import QtQuick
import QtQuick.Templates as T

// The named text styles every page shares, so ink and type size come from the
// theme instead of a `color:`/`font.pixelSize:` rule per label. The names match
// CommonUi::TextStyles in `theme.h`.
T.Label {
    id: control

    /// body | muted | caption | section | sectionWide | title | mono | accent | dim
    property string textStyle: "body"

    color: {
        switch (textStyle) {
        case "muted":
        case "caption":
            // TextStyles::Muted and TextStyles::Caption both use
            // SecondaryText; only the size differs.
            return Theme.muted
        case "section":
        case "sectionWide":
        case "accent":
            return Theme.accent
        case "dim":
            return Theme.dimText
        default:
            return Theme.text
        }
    }

    font.pixelSize: {
        switch (textStyle) {
        case "caption":
        case "section":
        case "mono":
            return Theme.xsFontSize
        default:
            return Theme.fontSize
        }
    }

    font.weight: (textStyle === "section" || textStyle === "sectionWide"
                  || textStyle === "title") ? Font.DemiBold : Font.Normal
    font.family: textStyle === "mono" ? Theme.monoFontFamily : Theme.fontFamily
    textFormat: Text.PlainText
    // Match the widgets' grid-fitted glyphs instead of Qt Quick's distance-field
    // text, which reads noticeably softer at the 12-13px UI sizes.
    renderType: Text.NativeRendering
}
