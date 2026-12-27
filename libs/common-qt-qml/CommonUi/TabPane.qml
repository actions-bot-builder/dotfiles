import QtQuick
import QtQuick.Layouts

// The shared TabWidget: a pane tab bar whose selected tab opens into the framed
// page below it. The C++ widget does this with two puppets - the bar paints the
// selected tab's sides down onto the frame, and a transparent overlay strokes
// the pane border, clearing its top edge under the tab (TabBar::paintEvent and
// TabPaneBorderOverlay). Here the frame strokes its own outline with that gap,
// using the bar's `openLeft`/`openRight`, so the two always agree.
//
// Usage:
//   TabPane {
//       tabs: ["One", "Two"]
//       Item {}   // page for "One"
//       Item {}   // page for "Two"
//   }
Column {
    id: root

    /// Tab titles, in bar order. The pages are the instance's children.
    property var tabs: []
    /// TabBar::setCloseButtonsVisible(): every tab gets a × slot.
    property bool closable: false
    /// "pane" opens the selected tab into the page; "document" is the plain
    /// QTabBar skin over a fully framed page.
    property string variant: "pane"
    property alias currentIndex: tabBarItem.currentIndex
    readonly property alias tabBar: tabBarItem
    signal tabCloseRequested(int index)

    default property alias content: stack.data
    /// kPaneBorderRadius in `tab_widget.cpp`.
    readonly property int frameRadius: Tokens.tabsPaneRadius

    spacing: 0

    TabBar {
        id: tabBarItem

        width: root.width
        tabs: root.tabs
        variant: root.variant
        connectToPane: true
        closable: root.closable
        onTabCloseRequested: (index) => root.tabCloseRequested(index)
    }

    Item {
        id: frame

        width: root.width
        height: root.height - tabBarItem.height

        Canvas {
            id: border

            anchors.fill: parent
            onWidthChanged: requestPaint()
            onHeightChanged: requestPaint()

            Connections {
                target: root
                function onCurrentIndexChanged() { border.requestPaint() }
                function onWidthChanged() { border.requestPaint() }
            }
            Connections {
                target: tabBarItem
                function onOpenLeftChanged() { border.requestPaint() }
            }

            onPaint: {
                const ctx = getContext("2d")
                ctx.reset()
                const w = width
                const h = height
                if (w <= 1 || h <= 1)
                    return
                const r = Math.min(root.frameRadius, Math.min(w, h) / 2)
                const openLeft = tabBarItem.openLeft
                const openRight = tabBarItem.openRight
                const hasOpen = openLeft >= 0 && openRight > openLeft

                // Stroke the frame in one path, leaving the selected tab's span
                // out of the top edge. A tab at the frame's left edge also owns
                // that corner, so its side border runs straight down.
                ctx.beginPath()
                if (!hasOpen || openLeft > r) {
                    if (hasOpen) {
                        ctx.moveTo(openLeft, 0.5)
                        ctx.lineTo(r, 0.5)
                    } else {
                        ctx.moveTo(w - r, 0.5)
                    }
                    ctx.quadraticCurveTo(0.5, 0.5, 0.5, r)
                    ctx.lineTo(0.5, h - r)
                    ctx.quadraticCurveTo(0.5, h - 0.5, r, h - 0.5)
                    ctx.lineTo(w - r, h - 0.5)
                    ctx.quadraticCurveTo(w - 0.5, h - 0.5, w - 0.5, h - r)
                    ctx.lineTo(w - 0.5, r)
                    ctx.quadraticCurveTo(w - 0.5, 0.5, w - r, 0.5)
                    if (hasOpen)
                        ctx.lineTo(Math.min(openRight, w - r), 0.5)
                } else {
                    // The opening covers the left corner: draw the right side
                    // and bottom only, plus the left border down from the tab.
                    ctx.moveTo(Math.min(openRight, w - r), 0.5)
                    ctx.lineTo(w - r, 0.5)
                    ctx.quadraticCurveTo(w - 0.5, 0.5, w - 0.5, r)
                    ctx.lineTo(w - 0.5, h - r)
                    ctx.quadraticCurveTo(w - 0.5, h - 0.5, w - r, h - 0.5)
                    ctx.lineTo(r, h - 0.5)
                    ctx.quadraticCurveTo(0.5, h - 0.5, 0.5, h - r)
                    ctx.lineTo(0.5, 0)
                }
                ctx.strokeStyle = Theme.controlTabsPaneBorder
                ctx.lineWidth = 1
                ctx.stroke()

                // The pane surface under the stroke; the tab paints its own
                // fill down to this row, so no window colour shows through.
                ctx.globalCompositeOperation = "destination-over"
                ctx.fillStyle = Theme.window
                ctx.fillRect(0, 0, w, h)
            }
        }

        StackLayout {
            id: stack

            anchors.fill: parent
            anchors.margins: 1
            currentIndex: root.currentIndex
        }
    }
}
