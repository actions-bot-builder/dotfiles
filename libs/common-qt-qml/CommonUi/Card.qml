import QtQuick

Rectangle {
    id: root

    property color accentColor: "transparent"

    color: Theme.surface
    radius: Tokens.cardRadius
    border.width: Tokens.geometryBorderWidth
    border.color: Tokens.cardBorderColor
    clip: true

    Rectangle {
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.right: parent.right
        height: 4
        gradient: Gradient {
            GradientStop { position: 0.0; color: Qt.rgba(0, 0, 0, 0.20) }
            GradientStop { position: 1.0; color: "transparent" }
        }
    }

    Rectangle {
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        anchors.left: parent.left
        width: Tokens.cardAccentStripeWidth
        color: root.accentColor
        visible: root.accentColor.a > 0
    }
}
