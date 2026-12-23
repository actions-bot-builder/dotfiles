pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls as QQC
import CommonUi

// Auto-sized text/notes tooltip. Positions use owning-window scene
// coordinates; showText and showNotes share the native TextPopover contract.
HoverPopover {
    id: control

    property string text: ""
    property int edgeMargin: 10
    property int horizontalTextInset: 16
    property int verticalTextInset: 14

    readonly property alias textLabel: label
    readonly property alias textScroller: scroller

    padding: 0
    offsetX: 14
    offsetY: 16
    autoHideMs: 120

    background: Item {
        Rectangle {
            anchors.fill: parent
            radius: Tokens.popoverRadius
            color: Theme.surface
            border.width: Tokens.geometryBorderWidth
            border.color: Theme.border
        }
        Rectangle {
            x: Tokens.geometryBorderWidth
            y: Tokens.geometryBorderWidth
            width: Math.max(0, parent.width - 2 * Tokens.geometryBorderWidth)
            height: Math.min(5, Math.max(0, parent.height - 2 * Tokens.geometryBorderWidth))
            radius: Math.max(0, Tokens.popoverRadius - Tokens.geometryBorderWidth)
            gradient: Gradient {
                GradientStop { position: 0; color: "#34000000" }
                GradientStop { position: 1; color: "#00000000" }
            }
        }
    }

    contentItem: Item {
        id: textContent

        TextMetrics {
            id: lineMetrics
            font.family: Theme.fontFamily
            font.pixelSize: Theme.smFontSize
        }

        Flickable {
            id: scroller
            anchors.fill: parent
            anchors.leftMargin: control.horizontalTextInset
            anchors.rightMargin: control.horizontalTextInset
            anchors.topMargin: control.verticalTextInset
            anchors.bottomMargin: control.verticalTextInset
            clip: true
            contentWidth: width
            contentHeight: label.implicitHeight
            boundsBehavior: Flickable.StopAtBounds

            Text {
                renderType: Text.NativeRendering
                id: label
                width: scroller.width
                text: control.text
                color: Theme.text
                font.family: Theme.fontFamily
                font.pixelSize: Theme.smFontSize
                wrapMode: Text.Wrap
                textFormat: Text.PlainText
                verticalAlignment: Text.AlignTop
                Accessible.name: control.text
            }

            QQC.ScrollBar.vertical: QQC.ScrollBar {
                policy: QQC.ScrollBar.AsNeeded
            }

            HoverHandler {
                onHoveredChanged: {
                    if (hovered)
                        control.cancelHide()
                    else
                        control.hideAfter(control.autoHideMs)
                }
            }
        }
    }

    function showText(value, sceneX, sceneY) {
        const textValue = value === undefined || value === null ? "" : String(value)
        text = textValue

        let maxLineWidth = 0
        const lines = textValue.split("\n")
        for (let index = 0; index < lines.length; ++index) {
            lineMetrics.text = lines[index]
            maxLineWidth = Math.max(maxLineWidth, lineMetrics.advanceWidth)
        }

        const screenWidth = parent ? parent.width : 1920
        const screenHeight = parent ? parent.height : 1080
        const maxAllowedWidth = Math.min(640, screenWidth - 40)
        let targetWidth = Math.max(280, Math.min(maxLineWidth + 40, 520))
        if (textValue.length > 200)
            targetWidth = Math.min(maxAllowedWidth, Math.max(targetWidth, 560))
        if (textValue.length > 400)
            targetWidth = Math.min(maxAllowedWidth, Math.max(targetWidth, 620))

        // The Quick overlay is constrained to its owner window. The native
        // popup can span a display, so also cap dimensions to this overlay.
        if (parent)
            targetWidth = Math.min(targetWidth, Math.max(1, parent.width - 2 * edgeMargin))
        width = targetWidth

        const neededHeight = label.implicitHeight + 2 * verticalTextInset
        const maxAllowedHeight = Math.max(120, screenHeight - 40)
        let targetHeight = Math.max(2 * verticalTextInset,
                                    Math.min(neededHeight, maxAllowedHeight))
        if (parent)
            targetHeight = Math.min(targetHeight, Math.max(1, parent.height - 2 * edgeMargin))
        height = targetHeight

        const host = parent
        if (!host)
            return

        const point = host.mapFromItem(null, sceneX, sceneY)
        let wantedX = point.x + offsetX
        let wantedY = point.y + offsetY
        if (wantedX + width > host.width - edgeMargin)
            wantedX = point.x - width - Math.abs(offsetX - 4)
        if (wantedY + height > host.height - edgeMargin)
            wantedY = point.y - height - Math.abs(offsetY - 4)

        x = Math.round(Math.max(edgeMargin,
                                Math.min(wantedX, Math.max(edgeMargin, host.width - width - edgeMargin))))
        y = Math.round(Math.max(edgeMargin,
                                Math.min(wantedY, Math.max(edgeMargin, host.height - height - edgeMargin))))
        cancelHide()
        open()
    }

    function showNotes(notes, sceneX, sceneY) {
        showText(notes, sceneX, sceneY)
    }
}
