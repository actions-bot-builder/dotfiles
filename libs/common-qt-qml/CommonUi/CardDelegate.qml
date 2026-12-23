pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls as QQC

// Selectable media/card row with a thumbnail, status stripe and independent
// action hit targets. `actions` is an array of action objects compatible with
// TableActionColumn.
Item {
    id: root

    property string title: ""
    property string subtitle: ""
    property url thumbnailSource: ""
    property string placeholderText: ""
    property color statusColor: "transparent"
    property string statusText: ""
    property color statusFill: Theme.accent
    property color statusInk: Theme.textOnAccent
    property var actions: []
    property bool selected: false
    property bool dimmed: false
    property int rowHeight: Tokens.listRowHeightThumbnail
    property int thumbnailWidth: Tokens.listThumbnailWidth
    property int thumbnailHeight: Tokens.listThumbnailHeight

    signal clicked()
    signal actionTriggered(int index, var action)

    implicitHeight: root.rowHeight

    Rectangle {
        anchors.fill: parent
        z: -1
        radius: Theme.smallRadius
        color: root.selected ? Theme.selection : (hover.hovered ? Theme.rowHover : Theme.surface)
        border.width: root.selected ? 1 : 0
        border.color: Theme.accent
        opacity: root.dimmed ? 0.6 : 1
    }

    Rectangle {
        anchors.left: parent.left
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        width: Tokens.cardAccentStripeWidth
        color: root.statusColor
        visible: root.statusColor.a > 0
    }

    Row {
        z: 1
        anchors.fill: parent
        anchors.leftMargin: Theme.space8 + (root.statusColor.a > 0 ? Tokens.cardAccentStripeWidth : 0)
        anchors.rightMargin: Theme.space8
        spacing: Theme.space8

        Item {
            width: root.thumbnailWidth
            height: Math.min(root.thumbnailHeight, parent.height - Theme.space4)
            anchors.verticalCenter: parent.verticalCenter

            Rectangle {
                anchors.fill: parent
                radius: Theme.xsRadius
                color: Theme.elevated
                border.width: 1
                border.color: Theme.artworkBorder
            }

            Image {
                id: thumbnail
                anchors.fill: parent
                anchors.margins: 1
                source: root.thumbnailSource
                fillMode: Image.PreserveAspectCrop
                asynchronous: true
                cache: true
                visible: status === Image.Ready
            }

            Text {
                renderType: Text.NativeRendering
                anchors.fill: parent
                visible: root.thumbnailSource.toString().length === 0 || thumbnail.status === Image.Error
                text: root.placeholderText
                color: Theme.dimText
                font.family: Theme.fontFamily
                font.pixelSize: Theme.smallFontSize
                horizontalAlignment: Text.AlignHCenter
                verticalAlignment: Text.AlignVCenter
                elide: Text.ElideRight
            }
        }

        Column {
            anchors.verticalCenter: parent.verticalCenter
            width: Math.max(0, parent.width - root.thumbnailWidth - actions.implicitWidth - statusBadge.implicitWidth - 3 * parent.spacing)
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
            id: statusBadge
            anchors.verticalCenter: parent.verticalCenter
            visible: root.statusText.length > 0
            color: root.statusFill
            radius: Tokens.badgeRadius
            implicitWidth: statusLabel.implicitWidth + 2 * Tokens.badgeTagPaddingX
            implicitHeight: statusLabel.implicitHeight + 2 * Tokens.badgeTagPaddingY

            Text {
                renderType: Text.NativeRendering
                id: statusLabel
                anchors.centerIn: parent
                text: root.statusText
                color: root.statusInk
                font.family: Theme.fontFamily
                font.pixelSize: Theme.xxsFontSize
                font.weight: Font.DemiBold
                font.capitalization: Font.AllUppercase
            }
        }

        Row {
            id: actions
            anchors.verticalCenter: parent.verticalCenter
            spacing: Tokens.tableActionButtonSpacing

            Repeater {
                model: root.actions

                delegate: Button {
                    required property int index
                    required property var modelData

                    compact: true
                    text: modelData.text || ""
                    icon.name: modelData.iconName || ""
                    icon.source: modelData.iconSource || ""
                    variant: modelData.variant || "default"
                    enabled: modelData.enabled !== false
                    QQC.ToolTip.visible: hovered && !!modelData.tooltip
                    QQC.ToolTip.text: modelData.tooltip || ""
                    Accessible.name: modelData.accessibleName || modelData.tooltip || modelData.text || modelData.iconName || qsTr("Action")

                    onClicked: {
                        if (typeof modelData.onTriggered === "function")
                            modelData.onTriggered()
                        root.actionTriggered(index, modelData)
                    }
                }
            }
        }
    }

    HoverHandler { id: hover }
    MouseArea {
        anchors.fill: parent
        z: 0
        acceptedButtons: Qt.LeftButton
        cursorShape: Qt.PointingHandCursor
        onClicked: root.clicked()
    }
}
