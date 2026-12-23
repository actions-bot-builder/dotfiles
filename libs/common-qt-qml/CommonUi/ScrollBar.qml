import QtQuick
import QtQuick.Controls as QQC
import QtQuick.Templates as T

T.ScrollBar {
    id: control

    property bool autoHide: false
    property bool areaHovered: false

    readonly property bool scrollable: control.size < 1.0
    readonly property bool revealed: scrollable && (
        control.policy === QQC.ScrollBar.AlwaysOn
        || control.active
        || control.hovered
        || control.pressed
        || control.areaHovered
    )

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
        opacity: control.revealed ? 1.0 : 0.0
        visible: opacity > 0.0

        Behavior on opacity {
            NumberAnimation {
                duration: Tokens.motionDurationHover
                easing.type: Easing.InOutQuad
            }
        }
    }

    contentItem: Rectangle {
        implicitWidth: Tokens.scrollbarExtent - 2 * Tokens.scrollbarHandleInset
        implicitHeight: Tokens.scrollbarHandleMinLength
        radius: Tokens.scrollbarHandleRadius
        color: control.pressed || control.hovered ? Tokens.scrollbarHandleHoverColor : Tokens.scrollbarHandleColor
        opacity: control.scrollable
            ? (control.autoHide ? (control.revealed ? 1.0 : 0.0) : 1.0)
            : 0.0
        visible: opacity > 0.0

        Behavior on opacity {
            NumberAnimation {
                duration: Tokens.motionDurationHover
                easing.type: Easing.InOutQuad
            }
        }
    }
}
