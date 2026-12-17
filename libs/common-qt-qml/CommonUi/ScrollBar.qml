import QtQuick
import QtQuick.Controls as QQC
import QtQuick.Templates as T

T.ScrollBar {
    id: control

    policy: QQC.ScrollBar.AsNeeded
    implicitWidth: Tokens.scrollbarExtent
    implicitHeight: Tokens.scrollbarExtent
    padding: Tokens.scrollbarHandleInset
    hoverEnabled: true

    background: Rectangle {
        implicitWidth: Tokens.scrollbarExtent
        implicitHeight: Tokens.scrollbarExtent
        color: Tokens.scrollbarTrackColor
        radius: Tokens.scrollbarHandleRadius
        visible: control.size < 1.0 && (control.policy === QQC.ScrollBar.AlwaysOn || control.active || control.hovered || control.pressed)
    }

    contentItem: Rectangle {
        implicitWidth: Tokens.scrollbarExtent - 2 * Tokens.scrollbarHandleInset
        implicitHeight: Tokens.scrollbarHandleMinLength
        radius: Tokens.scrollbarHandleRadius
        color: control.pressed || control.hovered ? Tokens.scrollbarHandleHoverColor : Tokens.scrollbarHandleColor
        opacity: control.size < 1.0 ? 1.0 : 0.0
    }
}
