pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls as QQC

// The bar the shared TabWidget installs: `setDrawBase(false)`, no expanding
// tabs and no focus.
//
// It is not a QQC.TabBar: Qt's TabBar stretches its buttons across the bar's
// width, which turns five tabs into five equal columns, while the widget bar
// sizes each tab to its label (`setExpanding(false)`). A Row of tabs keeps the
// size hints, and a ButtonGroup keeps the selection exclusive.
//
// The bar also keeps `connectorRows` rows under the tabs, where the selected
// tab's fill and side borders run on to the pane frame. TabButton draws each
// shape itself; the pane asks for `openLeft`/`openRight`, the span its top edge
// must leave open.
Item {
    id: control

    /// Tab titles in bar order.
    property var tabs: []
    /// "pane" (the TabWidget bar, open at the bottom) or "document" (a plain
    /// QTabBar skin: rounded chips with an underline).
    property string variant: "pane"
    /// Whether the selected tab's sides continue onto a pane frame below. A
    /// standalone bar (a closable document tab strip) has nothing to connect.
    property bool connectToPane: false
    property bool closable: false
    property int currentIndex: 0
    signal tabCloseRequested(int index)

    readonly property int count: repeater.count
    readonly property Item currentItem: count > 0 && currentIndex >= 0
                                        ? repeater.itemAt(currentIndex) : null
    /// tabBarGap(): the space a pane tab leaves after its right edge.
    readonly property int tabGap: Theme.contractTabsGapPx
    /// Rows between the tabs' bottoms and the pane's top edge.
    readonly property int connectorRows: 2
    readonly property int spacing: 0
    readonly property real contentHeight: Theme.controlHeight + 4

    readonly property real openLeft: currentItem ? Math.round(currentItem.x) + 1 : -1
    readonly property real openRight: currentItem
                                      ? Math.round(currentItem.x + currentItem.width) - tabGap - 1
                                      : -1

    implicitWidth: row.implicitWidth
    implicitHeight: contentHeight + connectorRows

    QQC.ButtonGroup {
        id: group
        exclusive: true
    }

    Row {
        id: row

        spacing: control.spacing

        Repeater {
            id: repeater
            model: control.tabs

            TabButton {
                required property int index
                required property string modelData

                text: modelData
                variant: control.variant
                closeButtonVisible: control.closable
                checked: index === control.currentIndex
                QQC.ButtonGroup.group: group
                onClicked: control.currentIndex = index
                onCloseRequested: control.tabCloseRequested(index)
            }
        }
    }

    // The tabs are created from `tabs`: until that repeater has items there is
    // no valid index, and clamping against a count of zero would throw the
    // caller's currentIndex away (a bar declared with `currentIndex: 1` would
    // silently fall back to the first tab).
    onCurrentIndexChanged: {
        if (count === 0 || currentIndex < 0)
            return
        if (currentIndex >= count) {
            currentIndex = count - 1
            return
        }
        connector.requestPaint()
    }
    onCountChanged: {
        if (count > 0 && currentIndex >= count)
            currentIndex = count - 1
        connector.requestPaint()
    }
    onWidthChanged: connector.requestPaint()

    Connections {
        target: control.currentItem
        function onXChanged() { connector.requestPaint() }
        function onWidthChanged() { connector.requestPaint() }
    }

    // The connector rows sit under the tab row: only that band is painted, so
    // the Canvas can be an ordinary child above the Row.
    Canvas {
        id: connector

        anchors.fill: parent
        onWidthChanged: requestPaint()
        onHeightChanged: requestPaint()

        onPaint: {
            const ctx = getContext("2d")
            ctx.reset()
            const top = control.contentHeight
            const rows = control.connectorRows
            // Document tabs float above the page, and a bar with no pane below
            // it has nothing to connect.
            if (!control.connectToPane || control.variant !== "pane"
                    || top <= 0 || rows <= 0 || control.openLeft < 0)
                return
            const left = control.openLeft
            const right = control.openRight
            if (right <= left)
                return

            // The selected tab's fill continues over the connector rows...
            ctx.fillStyle = Theme.window
            ctx.fillRect(left, top, right - left, rows)
            // ...between its own side borders, which carry down to the pane.
            ctx.fillStyle = Theme.controlTabsPaneBorder
            ctx.fillRect(left, top, 1, rows)
            ctx.fillRect(right, top, 1, rows)
        }
    }
}
