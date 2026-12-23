/*
    SPDX-FileCopyrightText: 2026 CommonUI contributors
    SPDX-License-Identifier: GPL-3.0-or-later

    Window picker for the pinned-thumbnail effect. KWin creates one instance of
    this scene for every output, so the list is shown on all monitors at once.
    The list only contains icons and captions: the pinned thumbnails themselves
    are painted by the effect with the compositor's own window rendering.
*/

import QtQuick
import QtQuick.Controls as QQC2
import QtQuick.Layouts
import org.kde.kirigami as Kirigami

FocusScope {
    id: root

    required property var controller

    focus: true

    function handlePanelClick(mouseEvent) {
        if (mouseEvent)
            mouseEvent.accepted = true
    }

    // Dim the desktop and dismiss the picker on a click outside the panel.
    Rectangle {
        anchors.fill: parent
        color: Qt.rgba(0, 0, 0, 0.35)

        MouseArea {
            objectName: "backdrop"

            anchors.fill: parent
            onClicked: root.controller.closePicker()
        }
    }

    Rectangle {
        id: panel
        anchors.centerIn: parent
        width: Math.min(root.width * 0.45, Kirigami.Units.gridUnit * 26)
        height: Math.min(root.height * 0.7, Kirigami.Units.gridUnit * 30)
        radius: Kirigami.Units.cornerRadius
        color: Kirigami.Theme.backgroundColor
        border.width: 1
        border.color: Qt.rgba(Kirigami.Theme.textColor.r, Kirigami.Theme.textColor.g,
                              Kirigami.Theme.textColor.b, 0.2)

        // Swallow clicks on empty panel space so they do not reach the backdrop
        // behind the panel and dismiss the picker.
        MouseArea {
            objectName: "panelClickCatcher"
            anchors.fill: parent
            acceptedButtons: Qt.AllButtons
            onClicked: (mouse) => root.handlePanelClick(mouse)
        }

        ColumnLayout {
            anchors.fill: parent
            anchors.margins: Kirigami.Units.largeSpacing
            spacing: Kirigami.Units.smallSpacing

            QQC2.Label {
                Layout.fillWidth: true
                text: qsTr("Pin windows")
                font.bold: true
            }

            QQC2.Label {
                objectName: "pinnedHeader"
                Layout.fillWidth: true
                visible: pinnedList.count > 0
                text: qsTr("Pinned")
                font: Kirigami.Theme.smallFont
                color: Kirigami.Theme.disabledTextColor
            }

            ListView {
                id: pinnedList
                objectName: "pinnedWindowList"

                visible: count > 0
                Layout.fillWidth: true
                Layout.preferredHeight: visible
                    ? Math.min(contentHeight, Kirigami.Units.gridUnit * 7.5) : 0
                clip: true
                focus: count > 0 && windowList.count === 0
                keyNavigationWraps: true
                boundsBehavior: Flickable.StopAtBounds
                model: root.controller.windowModel.pinnedModel
                currentIndex: count > 0 ? 0 : -1

                Keys.onEscapePressed: root.controller.closePicker()

                delegate: windowRowDelegate
            }

            QQC2.Label {
                objectName: "windowsHeader"
                Layout.fillWidth: true
                visible: windowList.count > 0
                text: qsTr("Windows")
                font: Kirigami.Theme.smallFont
                color: Kirigami.Theme.disabledTextColor
            }

            ListView {
                id: windowList
                objectName: "windowList"

                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                focus: count > 0
                keyNavigationWraps: true
                boundsBehavior: Flickable.StopAtBounds
                model: root.controller.windowModel.unpinnedModel
                currentIndex: count > 0 ? 0 : -1

                Keys.onEscapePressed: root.controller.closePicker()

                delegate: windowRowDelegate
            }

            QQC2.Label {
                Layout.fillWidth: true
                visible: pinnedList.count + windowList.count === 0
                text: qsTr("No open windows")
                horizontalAlignment: Text.AlignHCenter
                color: Kirigami.Theme.disabledTextColor
            }

            QQC2.Label {
                Layout.fillWidth: true
                text: qsTr("Click a window to pin or unpin it · Esc or a click outside closes")
                font: Kirigami.Theme.smallFont
                horizontalAlignment: Text.AlignHCenter
                color: Kirigami.Theme.disabledTextColor
            }
        }
    }

    Component {
        id: windowRowDelegate

        QQC2.ItemDelegate {
            id: row

            width: ListView.view.width
            implicitHeight: Kirigami.Units.gridUnit * 2.5
            hoverEnabled: true
            highlighted: ListView.isCurrentItem

            Accessible.role: Accessible.ListItem
            Accessible.name: model.caption
            Accessible.description: model.minimized ? qsTr("Minimized") : ""
            Accessible.checkable: true
            Accessible.checked: model.pinned

            onClicked: root.controller.togglePin(model.windowId)

            contentItem: RowLayout {
                spacing: Kirigami.Units.largeSpacing

                Kirigami.Icon {
                    Layout.preferredWidth: Kirigami.Units.iconSizes.smallMedium
                    Layout.preferredHeight: Kirigami.Units.iconSizes.smallMedium
                    source: model.icon
                }

                QQC2.Label {
                    Layout.fillWidth: true
                    text: model.caption
                    elide: Text.ElideRight
                    color: row.highlighted ? Kirigami.Theme.highlightedTextColor : Kirigami.Theme.textColor
                }

                Kirigami.Icon {
                    Layout.preferredWidth: Kirigami.Units.iconSizes.small
                    Layout.preferredHeight: Kirigami.Units.iconSizes.small
                    source: "window-pin"
                    color: model.pinned ? Kirigami.Theme.highlightColor : Kirigami.Theme.disabledTextColor
                }
            }
        }
    }
}
