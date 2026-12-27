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
    font.weight: Theme.fontWeight

    readonly property int rightGap: pane ? tabGap : 0
    readonly property int closeButtonSlot: closeButtonVisible
                                           ? Tokens.tabsCloseButtonSize + Tokens.tabsCloseButtonMargin
                                           : 0

    leftPadding: Tokens.tabsPaddingLeft
    // Reserve the right gap and close-button slot so the label stays clear
    // of both the tab separator gap and the × hit target (TabBar::tabSizeHint).
    // When non-closable, match leftPadding inside the tab box so the label
    // stays centered like CE_TabBarTabLabel.
    rightPadding: rightGap + (closeButtonVisible ? closeButtonSlot : Tokens.tabsPaddingLeft)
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
    implicitWidth: Math.max(52, Math.ceil(labelMetrics.width)
                            + Tokens.tabsPaddingLeft + Tokens.tabsPaddingRight
                            + closeButtonSlot + rightGap + Theme.space8)

    contentItem: Text {
        text: control.text
        textFormat: Text.PlainText
        color: control.inkColor
        font: control.font
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
    }

    // The bar's own close button: centered inside the 22px slot inset from
    // the tab's right border (left of tabGap), matching TabBar::attachCloseButton().
    Item {
        id: closeButton

        anchors.right: parent.right
        anchors.rightMargin: control.rightGap + Tokens.tabsCloseButtonMargin
        anchors.verticalCenter: parent.verticalCenter
        width: Tokens.tabsCloseButtonSize
        height: Tokens.tabsCloseButtonSize
        visible: control.closeButtonVisible

        Text {
            renderType: Text.NativeRendering
            anchors.centerIn: parent
            text: "\u00d7"
            font.family: Theme.fontFamily
            font.pixelSize: 14
            color: closeArea.containsMouse || closeArea.pressed ? Theme.text : Theme.dimText
        }

        MouseArea {
            id: closeArea
            anchors.fill: parent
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
            ctx.strokeStyle = Theme.controlTabsPaneBorder
            ctx.lineWidth = 1
            ctx.stroke()
        }
    }
}
