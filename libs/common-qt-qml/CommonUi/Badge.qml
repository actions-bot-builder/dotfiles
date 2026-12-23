import QtQuick

// A small uppercase status pill: the fill carries the state, the ink stays
// readable on it.
Rectangle {
    id: root

    property string text
    /// success | warning | danger | neutral
    property string variant: "neutral"

    implicitWidth: label.implicitWidth + 2 * Tokens.badgeTagPaddingX
    implicitHeight: label.implicitHeight + 2 * Tokens.badgeTagPaddingY
    radius: Tokens.badgeRadius
    color: {
        switch (variant) {
        case "success":
            return Theme.success
        case "warning":
            return Theme.warning
        case "danger":
            return Theme.danger
        default:
            return Theme.raised
        }
    }

    Text {
        renderType: Text.NativeRendering
        id: label
        anchors.centerIn: parent
        text: root.text
        color: root.variant === "neutral" ? Theme.text : Theme.textOnAccent
        font.family: Theme.fontFamily
        font.pixelSize: Theme.xxsFontSize
        font.weight: Font.DemiBold
        font.capitalization: Font.AllUppercase
        font.letterSpacing: 0.5
    }
}
