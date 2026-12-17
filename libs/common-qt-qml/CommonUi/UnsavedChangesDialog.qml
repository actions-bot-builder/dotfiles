import QtQuick
import QtQuick.Layouts

// Three-way prompt used before closing a document with unsaved edits.
ChromeDialog {
    id: control

    property string description: ""
    property string saveText: qsTr("Save")
    property string discardText: qsTr("Discard")
    property string cancelText: qsTr("Cancel")

    signal saveRequested()
    signal discardRequested()
    signal cancelled()
    signal choiceMade(string choice)

    width: 460
    height: Math.max(190, body.implicitHeight + Tokens.windowTitlebarHeight + 3 * Theme.padding)

    contentItem: ColumnLayout {
        id: body
        spacing: Theme.space12

        Label {
            Layout.fillWidth: true
            text: control.description
            textStyle: "body"
            wrapMode: Text.Wrap
        }
    }

    footer: RowLayout {
        spacing: Theme.space8

        Item { Layout.fillWidth: true }

        Button {
            text: control.cancelText
            compact: true
            variant: "flat"
            onClicked: {
                control.cancelled()
                control.choiceMade("cancel")
                control.reject()
            }
        }

        Button {
            text: control.discardText
            compact: true
            variant: "danger"
            onClicked: {
                control.discardRequested()
                control.choiceMade("discard")
                control.reject()
            }
        }

        Button {
            text: control.saveText
            compact: true
            variant: "success"
            onClicked: {
                control.saveRequested()
                control.choiceMade("save")
                control.accept()
            }
        }
    }
}
