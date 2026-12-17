import QtQuick
import QtQuick.Layouts

// Temporary toast with an explicit Undo action and countdown progress. A
// posted toast is attached to ToastStack; standalone instances work too.
Item {
    id: control

    property string title: qsTr("Action completed")
    property string message: ""
    property int timeoutMs: Tokens.motionDurationToastDefault
    property var undoAction: null
    property Item stack: null
    property real progress: 1.0

    signal undoRequested()
    signal dismissed()

    implicitWidth: 360
    implicitHeight: toastContent.implicitHeight + 2 * Theme.space8

    function dismiss() {
        if (stack)
            ToastStack.dismiss(control)
        else {
            visible = false
            dismissed()
        }
    }

    function undo() {
        undoRequested()
        if (typeof undoAction === "function")
            undoAction()
        dismiss()
    }

    Timer {
        id: expiry
        interval: control.timeoutMs
        running: control.timeoutMs > 0
        repeat: false
        onTriggered: control.dismiss()
    }

    NumberAnimation on progress {
        from: 1.0
        to: 0.0
        duration: control.timeoutMs
        running: control.timeoutMs > 0 && control.visible
    }

    Rectangle {
        anchors.fill: parent
        radius: Tokens.popoverToastRadius
        color: Theme.successSurface
        border.width: Tokens.geometryBorderWidth
        border.color: Theme.success

        Rectangle {
            anchors.left: parent.left
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            width: Tokens.popoverToastAccentWidth
            radius: parent.radius
            color: Theme.success
        }
    }

    ColumnLayout {
        id: toastContent
        anchors.fill: parent
        anchors.margins: Theme.space8
        spacing: Theme.space4

        RowLayout {
            Layout.fillWidth: true
            Label {
                Layout.fillWidth: true
                text: control.title
                textStyle: "section"
                wrapMode: Text.Wrap
            }
            Button {
                text: "×"
                compact: true
                variant: "flat"
                Accessible.name: qsTr("Dismiss notification")
                onClicked: control.dismiss()
            }
        }

        Label {
            Layout.fillWidth: true
            visible: control.message.length > 0
            text: control.message
            textStyle: "muted"
            wrapMode: Text.Wrap
        }

        RowLayout {
            Layout.fillWidth: true
            Item { Layout.fillWidth: true }
            Button {
                text: qsTr("Undo")
                compact: true
                variant: "accent"
                onClicked: control.undo()
            }
        }

        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: Tokens.geometryBorderWidth
            color: Qt.rgba(Theme.success.r, Theme.success.g, Theme.success.b, 0.35)
            transformOrigin: Item.Left
            scale: Math.max(0, Math.min(1, control.progress))
        }
    }
}
