pragma ComponentBehavior: Bound

import QtQuick
import CommonUi

// Small QDialogButtonBox counterpart for the standard dialog action roles.
// Each action uses the same QProxyStyle button component as the rest of the
// Quick module.
Item {
    id: control

    property int orientation: Qt.Horizontal
    property int buttonSpacing: Tokens.space8
    property string acceptText: qsTr("OK")
    property string cancelText: qsTr("Cancel")
    property string applyText: qsTr("Apply")
    property bool acceptButtonVisible: true
    property bool cancelButtonVisible: true
    property bool applyButtonVisible: true
    property bool acceptButtonEnabled: true
    property bool cancelButtonEnabled: true
    property bool applyButtonEnabled: true

    signal accepted()
    signal rejected()
    signal applied()

    implicitWidth: Math.max(0, buttonFlow.childrenRect.width)
    implicitHeight: Math.max(0, buttonFlow.childrenRect.height)

    function activate(role) {
        switch (role) {
        case "accept":
            accepted()
            return true
        case "cancel":
            rejected()
            return true
        case "apply":
            applied()
            return true
        default:
            return false
        }
    }

    function buttonText(role) {
        if (role === "accept") return acceptText
        if (role === "cancel") return cancelText
        if (role === "apply") return applyText
        return ""
    }

    function buttonVisible(role) {
        if (role === "accept") return acceptButtonVisible
        if (role === "cancel") return cancelButtonVisible
        if (role === "apply") return applyButtonVisible
        return false
    }

    function buttonEnabled(role) {
        if (role === "accept") return acceptButtonEnabled
        if (role === "cancel") return cancelButtonEnabled
        if (role === "apply") return applyButtonEnabled
        return false
    }

    Flow {
        id: buttonFlow
        objectName: "dialogButtonBoxFlow"
        anchors.right: parent.right
        anchors.verticalCenter: parent.verticalCenter
        flow: control.orientation === Qt.Vertical ? Flow.TopToBottom : Flow.LeftToRight
        layoutDirection: Qt.LeftToRight
        spacing: control.buttonSpacing

        Repeater {
            model: ["accept", "cancel", "apply"]

            delegate: Button {
                required property string modelData

                objectName: "dialogButtonBox_" + modelData
                text: control.buttonText(modelData)
                visible: control.buttonVisible(modelData)
                enabled: control.buttonEnabled(modelData)
                compact: false

                onClicked: control.activate(modelData)
            }
        }
    }
}
