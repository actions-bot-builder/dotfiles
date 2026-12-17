import QtQuick

// Compact card row with a leading status stripe and an optional trailing slot.
Card {
    id: root

    property string title: ""
    property string subtitle: ""
    property string badgeText: ""
    property color badgeColor: Theme.accent
    property color badgeTextColor: Theme.textOnAccent
    property bool selected: false
    property int cardHeight: Theme.listRowHeightDefault
    default property alias actionContent: actions.data

    signal clicked()

    implicitHeight: root.cardHeight
    color: selected ? Theme.selection : Theme.surface
    border.color: selected ? Theme.accent : Tokens.cardBorderColor

    Row {
        z: 1
        anchors.fill: parent
        anchors.leftMargin: Tokens.cardAccentStripeWidth + Theme.space8
        anchors.rightMargin: Theme.space8
        spacing: Theme.space8

        Column {
            anchors.verticalCenter: parent.verticalCenter
            width: Math.max(0, parent.width - actions.width - (root.badgeText.length > 0 ? badge.width + Theme.space8 : 0))
            spacing: Theme.space2

            Text {
                renderType: Text.NativeRendering
                width: parent.width
                text: root.title
                color: Theme.text
                font.family: Theme.fontFamily
                font.pixelSize: Theme.fontSize
                font.weight: Font.DemiBold
                elide: Text.ElideRight
            }

            Text {
                renderType: Text.NativeRendering
                width: parent.width
                visible: root.subtitle.length > 0
                text: root.subtitle
                color: Theme.muted
                font.family: Theme.fontFamily
                font.pixelSize: Theme.smallFontSize
                elide: Text.ElideRight
            }
        }

        Rectangle {
            id: badge
            anchors.verticalCenter: parent.verticalCenter
            visible: root.badgeText.length > 0
            color: root.badgeColor
            radius: Tokens.badgeRadius
            implicitWidth: badgeLabel.implicitWidth + 2 * Tokens.badgeTagPaddingX
            implicitHeight: badgeLabel.implicitHeight + 2 * Tokens.badgeTagPaddingY

            Text {
                renderType: Text.NativeRendering
                id: badgeLabel
                anchors.centerIn: parent
                text: root.badgeText
                color: root.badgeTextColor
                font.family: Theme.fontFamily
                font.pixelSize: Theme.xxsFontSize
                font.weight: Font.DemiBold
                font.capitalization: Font.AllUppercase
            }
        }

        Item {
            id: actions
            anchors.verticalCenter: parent.verticalCenter
            implicitWidth: childrenRect.width
            implicitHeight: childrenRect.height
        }
    }

    MouseArea {
        anchors.fill: parent
        acceptedButtons: Qt.LeftButton
        cursorShape: Qt.PointingHandCursor
        onClicked: root.clicked()
    }
}
