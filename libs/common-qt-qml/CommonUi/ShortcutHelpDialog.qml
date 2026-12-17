pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts

// Two-column shortcut reference. Each entry has a sequence and description.
ChromeDialog {
    id: control

    property var entries: []
    width: 560
    height: 480

    contentItem: ColumnLayout {
        spacing: Theme.space8

        RowLayout {
            Layout.fillWidth: true
            Label { Layout.preferredWidth: Theme.space48 + Theme.space32; text: qsTr("Shortcut"); textStyle: "section" }
            Label { Layout.fillWidth: true; text: qsTr("Action"); textStyle: "section" }
        }

        ListView {
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            model: control.entries.filter(function (entry) {
                return entry && String(entry.description || "").length > 0
            })

            delegate: RowLayout {
                id: entryRow
                required property var modelData
                width: ListView.view.width
                height: Math.max(keyLabel.implicitHeight, description.implicitHeight) + Theme.space8
                spacing: Theme.space12

                Rectangle {
                    Layout.preferredWidth: Theme.space48 + Theme.space32
                    Layout.alignment: Qt.AlignVCenter
                    implicitHeight: keyLabel.implicitHeight + Theme.space4
                    radius: Theme.xsRadius
                    color: Theme.elevated
                    border.width: Tokens.geometryBorderWidth
                    border.color: Theme.borderSubtle

                    Label {
                        id: keyLabel
                        anchors.centerIn: parent
                        text: String(entryRow.modelData.sequence || entryRow.modelData.keys || "")
                        textStyle: "mono"
                        horizontalAlignment: Text.AlignHCenter
                    }
                }

                Label {
                    id: description
                    Layout.fillWidth: true
                    text: String(entryRow.modelData.description)
                    wrapMode: Text.Wrap
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            Item { Layout.fillWidth: true }
            Button {
                text: qsTr("Close")
                compact: true
                variant: "primary"
                onClicked: control.reject()
            }
        }
    }
}
