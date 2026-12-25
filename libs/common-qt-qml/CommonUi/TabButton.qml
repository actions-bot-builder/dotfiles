import QtQuick
import QtQuick.Controls as QQC

// CE_TabBarTabShape for the two tab skins the widget library uses:
//
// - `pane`: drawPaneTabShape() in `style_controls.cpp`, the bar above a framed
//   page. A shape open at the bottom, so the selected tab joins the pane under
//   it: no bottom edge, the right 4px is the bar's gap, the sides are
//   quad-curved at the theme radius, and the fill is @window when selected,
//   @selection on hover and @surface otherwise.
// - `document`: the plain QTabBar skin, a rounded chip over the page. The fill
//   is @focused when selected and @elevated on hover, and the selected chip
//   carries a 1px @border underline inset by 4px.
//
// The pane skin is a demi-bold label that turns @accent when selected; the
// document one keeps the bar's font and uses @text for the selected title.
QQC.TabButton {
    id: control

    /// "pane" (the TabWidget bar) or "document" (a plain QTabBar).
    property string variant: "pane"
    /// tabBarGap() in the widget style: the space after a tab's right edge.
    property int tabGap: Tokens.tabsGap
    property bool compact: false
    /// TabBar::setCloseButtonsVisible(): the × slot tabs gain while closable.
    property bool closeButtonVisible: false
    signal closeRequested()

    readonly property bool pane: variant === "pane"
    readonly property color fillColor: {
        if (pane)
            return checked ? Theme.controlTabsPaneSelectedBg : (hovered ? Theme.controlTabsPaneHoverBg : Theme.controlTabsPaneIdleBg)
        return checked ? Theme.focused : (hovered ? Theme.elevated : "transparent")
    }
    readonly property color inkColor: {
        if (pane)
            return checked ? Theme.controlTabsPaneSelectedInk : (hovered ? Theme.text
                                                      : mix(Theme.muted, Theme.dimText, 0.35))
        return checked ? Theme.text : mix(Theme.muted, Theme.dimText, 0.35)
    }

    function mix(base, tint, amount) {
        return Qt.rgba(base.r + amount * (tint.r - base.r),
                       base.g + amount * (tint.g - base.g),
                       base.b + amount * (tint.b - base.b), 1)
    }

    hoverEnabled: true
    focusPolicy: Qt.NoFocus
    font.family: Theme.fontFamily
    font.pixelSize: compact ? Theme.smallFontSize : Theme.smFontSize
    // Tab labels are demi-bold: the whole bar in the pane skin, only the
    // selected chip in the document one.
    font.weight: pane || checked ? Font.DemiBold : Font.Normal

    leftPadding: Tokens.tabsPaddingLeft
    // TabBar::tabSizeHint: the close button reserves its slot on the right.
    rightPadding: Tokens.tabsPaddingRight + (closeButtonVisible ? 8 : 0)
    topPadding: 0
    bottomPadding: 1

    TextMetrics {
        id: labelMetrics
        font: control.font
        text: control.text
    }

    implicitHeight: Theme.controlHeight + 4
    // kLabelSlack in the C++ bar: a few pixels of breathing room so the label
    // is not elided by a rounding error in its own metrics. The bar keeps tabs
    // at this width instead of stretching them across the window.
    implicitWidth: Math.max(52, Math.ceil(labelMetrics.width) + leftPadding + rightPadding
                            + (pane ? tabGap : 0) + Theme.space8)

    contentItem: Text {
        text: control.text
        textFormat: Text.PlainText
        color: control.inkColor
        font: control.font
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
    }

    // The bar's own close button: a bare × at the tab's right edge, in the
    // label's ink. TabBar::attachCloseButton() uses the same 22px slot.
    Text {
        renderType: Text.NativeRendering
        anchors.right: parent.right
        anchors.rightMargin: control.closeButtonVisible ? Tokens.tabsCloseButtonMargin : 0
        anchors.verticalCenter: parent.verticalCenter
        visible: control.closeButtonVisible
        text: "\u00d7"
        font.family: Theme.fontFamily
        font.pixelSize: 14
        color: closeArea.containsMouse || closeArea.pressed ? Theme.text : Theme.dimText

        MouseArea {
            id: closeArea
            anchors.fill: parent
            anchors.margins: -4
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onClicked: control.closeRequested()
        }
    }

    background: Canvas {
        id: shape

        anchors.fill: parent
        onWidthChanged: requestPaint()
        onHeightChanged: requestPaint()

        Connections {
            target: control
            function onCheckedChanged() { shape.requestPaint() }
            function onHoveredChanged() { shape.requestPaint() }
            function onVariantChanged() { shape.requestPaint() }
        }

        onPaint: {
            const ctx = getContext("2d")
            ctx.reset()

            const w = width - (control.pane ? control.tabGap : 0)
            // The pane body runs one row past the tab's own rect, so the bar
            // meets the pane's top edge without a sliver of window between them.
            const h = height + 1
            if (w <= 2 || h <= 2)
                return

            if (!control.pane) {
                // CE_TabBarTabShape default branch: the chip is inset by one
                // row, leaves two rows under an unselected tab, and the selected
                // chip runs to the bar's bottom row.
                const inset = 1
                const bottom = control.checked ? 1 : 2
                const r = Math.min(Theme.radius, (w - 2 * inset) / 2)
                const cw = w - 2 * inset
                const ch = h - inset - bottom
                if (cw <= 2 || ch <= 2)
                    return
                ctx.beginPath()
                ctx.moveTo(inset, inset + r)
                ctx.quadraticCurveTo(inset, inset, inset + r, inset)
                ctx.lineTo(inset + cw - r, inset)
                ctx.quadraticCurveTo(inset + cw, inset, inset + cw, inset + r)
                ctx.lineTo(inset + cw, inset + ch)
                ctx.lineTo(inset, inset + ch)
                ctx.closePath()
                ctx.fillStyle = control.fillColor
                ctx.fill()

                if (control.checked) {
                    // The selected tab's underline: 1px @border, inset 4px.
                    ctx.fillStyle = Theme.border
                    ctx.fillRect(4, h - 2, w - 8, 1)
                }
                return
            }

            const r = Math.min(Theme.radius, w / 2)

            ctx.beginPath()
            ctx.moveTo(0, h)
            ctx.lineTo(0, r)
            ctx.quadraticCurveTo(0, 0, r, 0)
            ctx.lineTo(w - r, 0)
            ctx.quadraticCurveTo(w, 0, w, r)
            ctx.lineTo(w, h)
            ctx.closePath()
            ctx.fillStyle = control.fillColor
            ctx.fill()

            // Three sides only: the bottom stays open.
            ctx.beginPath()
            ctx.moveTo(0.5, h)
            ctx.lineTo(0.5, r)
            ctx.quadraticCurveTo(0.5, 0.5, r, 0.5)
            ctx.lineTo(w - r - 0.5, 0.5)
            ctx.quadraticCurveTo(w - 0.5, 0.5, w - 0.5, r)
            ctx.lineTo(w - 0.5, h)
            ctx.strokeStyle = Tokens.tabsPaneBorder
            ctx.lineWidth = 1
            ctx.stroke()

            // REGRESSION GUARD: the selected tab's accent indicator, matching
            // drawPaneTabShape() so the active tab stays unambiguous.
            if (control.checked) {
                const indicatorHeight = Tokens.tabsPaneIndicatorHeight
                const inset = Math.max(r, 4)
                const indicatorWidth = Math.max(0, w - 2 * inset)
                if (indicatorWidth > 0) {
                    ctx.fillStyle = Theme.controlTabsPaneSelectedInk
                    ctx.fillRect(inset, 1, indicatorWidth, indicatorHeight)
                }
            }
        }
    }
}
