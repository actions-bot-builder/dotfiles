import QtQuick

// A label that acts like a link: the pointer cursor, a hover ink change and a
// `clicked` signal. Use it for text that opens or toggles something, so a link
// reads differently from the plain text beside it and never carries a one-off
// HoverHandler/TapHandler pair in the page.
//
// Set `restColor` instead of `color`: `color` is the hover-aware binding.
Text {
    id: control

    objectName: "clickableText"

    /// Ink at rest. A page sets this, never `color`.
    property color restColor: Theme.text
    /// Ink under the pointer, so the text reads as the affordance it is.
    property color hoverColor: Theme.accentText
    property bool interactive: true

    readonly property bool hovered: hoverHover.hovered && interactive

    color: hovered ? hoverColor : restColor
    renderType: Text.NativeRendering
    font.family: Theme.fontFamily
    font.weight: Theme.fontWeight

    signal clicked()

    HoverHandler {
        id: hoverHover

        objectName: "clickableTextHover"
        enabled: control.interactive
        cursorShape: Qt.PointingHandCursor
    }

    TapHandler {
        objectName: "clickableTextTap"
        enabled: control.interactive
        acceptedButtons: Qt.LeftButton
        onTapped: control.clicked()
    }
}
