import QtQuick
import QtQuick.Controls as QQC

// Frameless card positioned near a caller-supplied pointer or trigger. The
// card is clamped to its popup parent and hides after a configurable delay.
QQC.Popup {
    id: control

    property int autoHideMs: 120
    property int offsetX: 14
    property int offsetY: 16
    property bool dismissOnEscape: true

    padding: Tokens.popoverPaddingX
    closePolicy: QQC.Popup.CloseOnPressOutside
                 | (dismissOnEscape ? QQC.Popup.CloseOnEscape : QQC.Popup.NoAutoClose)
    background: Rectangle {
        radius: Tokens.popoverRadius
        color: Theme.elevated
        border.width: Tokens.geometryBorderWidth
        border.color: Theme.border
    }

    contentItem: Item {
        id: content
        implicitWidth: childrenRect.width
        implicitHeight: childrenRect.height

        HoverHandler {
            onHoveredChanged: {
                if (hovered)
                    hideTimer.stop()
                else
                    control.hideAfter(control.autoHideMs)
            }
        }
    }

    function showAt(globalX, globalY) {
        const host = parent
        const hostWidth = host ? host.width : 0
        const hostHeight = host ? host.height : 0
        const localPoint = host ? host.mapFromItem(null, globalX, globalY) : Qt.point(globalX, globalY)
        const wantedX = localPoint.x + offsetX
        const wantedY = localPoint.y + offsetY
        x = Math.max(0, Math.min(wantedX, Math.max(0, hostWidth - width)))
        y = Math.max(0, Math.min(wantedY, Math.max(0, hostHeight - height)))
        open()
        hideTimer.restart()
    }

    function hideAfter(delayMs) {
        hideTimer.interval = delayMs >= 0 ? delayMs : autoHideMs
        hideTimer.restart()
    }

    function cancelHide() { hideTimer.stop() }

    Timer {
        id: hideTimer
        interval: control.autoHideMs
        repeat: false
        onTriggered: control.close()
    }
}
