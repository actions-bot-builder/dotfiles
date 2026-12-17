import QtQuick

// The pointer target for content that is already drawn: the shared pointing
// cursor and click handling in one item. Drop it over the text or panel that
// should be clickable (`anchors.fill: parent`) instead of repeating a
// HoverHandler/TapHandler pair, which is how a clickable element ends up with
// the arrow cursor.
Item {
    id: control

    objectName: "clickableArea"

    property bool interactive: true

    /// True while the pointer is over the area, for a host that also shows a
    /// tooltip or a hover state of its own.
    readonly property bool hovered: areaHover.hovered && interactive

    signal clicked()

    HoverHandler {
        id: areaHover

        objectName: "clickableAreaHover"
        enabled: control.interactive
        cursorShape: Qt.PointingHandCursor
    }

    TapHandler {
        objectName: "clickableAreaTap"
        enabled: control.interactive
        acceptedButtons: Qt.LeftButton
        onTapped: control.clicked()
    }
}
