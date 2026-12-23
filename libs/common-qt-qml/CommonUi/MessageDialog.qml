import QtQuick
import QtQuick.Layouts

// Framed alert or confirmation dialog. `severity` accepts info, warning,
// question or error. Message text is plain text so API errors and paths cannot
// be interpreted as markup.
ChromeDialog {
    id: control

    property string message: ""
    property string severity: "info"
    property bool confirmation: false
    property string acceptText: qsTr("OK")
    property string cancelText: qsTr("Cancel")

    signal confirmed()
    signal cancelled()

    width: 440
    height: Math.max(190, contentColumn.implicitHeight + Tokens.windowTitlebarHeight + 3 * Theme.padding)

    contentItem: ColumnLayout {
        id: contentColumn
        spacing: Theme.space12

        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.space12

            Label {
                Layout.preferredWidth: Theme.space32
                Layout.alignment: Qt.AlignTop
                text: control.severity === "warning" ? "⚠"
                      : control.severity === "question" ? "?"
                      : control.severity === "error" ? "×" : "ⓘ"
                color: control.severity === "error" ? Theme.danger
                       : control.severity === "warning" ? Theme.warning : Theme.info
                font.pixelSize: Theme.xlFontSize
                horizontalAlignment: Text.AlignHCenter
            }

            Label {
                Layout.fillWidth: true
                Layout.alignment: Qt.AlignVCenter
                text: control.message
                textStyle: "body"
                wrapMode: Text.Wrap
                Accessible.role: Accessible.StaticText
            }
        }
    }

    footer: RowLayout {
        spacing: Theme.space8

        Item { Layout.fillWidth: true }

        Button {
            visible: control.confirmation
            text: control.cancelText
            compact: true
            variant: "flat"
            onClicked: {
                control.cancelled()
                control.reject()
            }
        }

        Button {
            text: control.acceptText
            compact: true
            variant: control.severity === "error" ? "danger" : "primary"
            onClicked: control.accept()
        }
    }

    Connections {
        target: control
        function onAccepted() {
            if (control.confirmation)
                control.confirmed()
        }
    }
}
