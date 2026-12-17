pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls as QQC

// Compact action buttons for one table cell. Each action is an object with
// text, iconName, iconSource, variant, tooltip, enabled and onTriggered fields.
Item {
    id: root

    property var actions: []
    property int buttonHeight: Tokens.geometryControlHeightPx - Tokens.tableActionButtonInsetY

    signal actionTriggered(int index, var action)

    implicitWidth: buttons.implicitWidth
    implicitHeight: buttons.implicitHeight

    Row {
        id: buttons

        anchors.left: parent.left
        anchors.leftMargin: Theme.space4
        anchors.verticalCenter: parent.verticalCenter
        spacing: Tokens.tableActionButtonSpacing

        Repeater {
            model: root.actions

            delegate: Button {
                required property int index
                required property var modelData

                compact: true
                height: root.buttonHeight
                implicitHeight: root.buttonHeight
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
