import QtQuick

// One row of a compact list: the shared row states (selection, alternate rows)
// plus the pointer hover fill, so a list does not have to invent its own and
// silently end up without a hover highlight. Put the row's content in the
// default property; use `clicked` for the action and `hovered` for row actions.
Rectangle {
    id: control

    default property alias content: contentItem.data
    property bool selected: false
    property bool alternate: false
    property bool clickable: true
    /// Row fill when it is neither selected, hovered nor alternating.
    property color baseColor: "transparent"
    property color selectedColor: Theme.controlListRowSelected
    property color alternateColor: Theme.tableRowAlternateBg
    property color hoverColor: Theme.controlListRowHover
    /// A disabled row keeps its fill but takes no pointer and emits no click.
    property bool interactive: true

    readonly property bool hovered: rowHover.hovered

    signal clicked()

    implicitHeight: Theme.listRowHeightCompact
    height: implicitHeight
    color: selected ? selectedColor
         : (hovered ? hoverColor
                    : (alternate ? alternateColor : baseColor))

    Item {
        id: contentItem
        anchors.fill: parent
    }

    HoverHandler {
        id: rowHover

        objectName: "listRowHover"
        enabled: control.interactive
        cursorShape: Qt.PointingHandCursor
    }

    TapHandler {
        objectName: "listRowTap"
        enabled: control.interactive && control.clickable
        acceptedButtons: Qt.LeftButton
        onTapped: control.clicked()
    }
}
