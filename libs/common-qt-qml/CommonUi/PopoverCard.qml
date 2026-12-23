pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls as QQC

// Rounded, theme-painted popup surface. Coordinates passed to showAt are in
// the owning window's scene coordinate system, matching mapToItem(null, ...).
QQC.Popup {
    id: control

    default property alias cardContentData: cardContent.data

    property color borderColor: Theme.border
    property int edgeMargin: 8
    property int anchorGap: 4

    parent: QQC.Overlay.overlay
    modal: false
    focus: false
    padding: 0
    closePolicy: QQC.Popup.CloseOnPressOutside | QQC.Popup.CloseOnEscape
    implicitWidth: cardContent.implicitWidth
    implicitHeight: cardContent.implicitHeight

    background: Item {
        Rectangle {
            anchors.fill: parent
            radius: Tokens.popoverRadius
            color: Theme.surface
            border.width: Tokens.geometryBorderWidth
            border.color: control.borderColor
        }

        // The native panel has a soft inset shade along the upper edge.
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
        id: cardContent
        implicitWidth: childrenRect.width
        implicitHeight: childrenRect.height
    }

    function showBelow(anchor) {
        if (!anchor || !parent)
            return

        const host = parent
        const point = anchor.mapToItem(host, 0, anchor.height)
        const minX = Math.min(edgeMargin, Math.max(0, host.width - width))
        const maxX = Math.max(minX, host.width - width - edgeMargin)
        const minY = Math.min(edgeMargin, Math.max(0, host.height - height))
        const maxY = Math.max(minY, host.height - height - edgeMargin)
        const belowY = point.y + anchorGap
        const aboveY = point.y - anchorGap - height

        x = Math.round(Math.max(minX, Math.min(point.x, maxX)))
        y = Math.round(belowY + height <= host.height - edgeMargin
                       ? Math.max(minY, Math.min(belowY, maxY))
                       : Math.max(minY, Math.min(aboveY, maxY)))
        open()
    }

    function showAt(sceneX, sceneY) {
        if (!parent)
            return

        const host = parent
        const point = host.mapFromItem(null, sceneX, sceneY)
        const minX = Math.min(edgeMargin, Math.max(0, host.width - width))
        const maxX = Math.max(minX, host.width - width - edgeMargin)
        const minY = Math.min(edgeMargin, Math.max(0, host.height - height))
        const maxY = Math.max(minY, host.height - height - edgeMargin)

        x = Math.round(Math.max(minX, Math.min(point.x, maxX)))
        y = Math.round(Math.max(minY, Math.min(point.y, maxY)))
        open()
    }
}
