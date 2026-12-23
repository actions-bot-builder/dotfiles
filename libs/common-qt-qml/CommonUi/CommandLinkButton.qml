import QtQuick
import QtQuick.Layouts
import CommonUi

// QCommandLinkButton-style action: a prominent command title and supporting
// text remain one accessible, keyboard-activatable button.
Button {
    id: control

    property string description: ""
    property string commandMark: "›"
    property color commandMarkColor: Theme.accent
    property color descriptionColor: Theme.muted

    readonly property string accessibleText: description.length > 0
            ? text + ". " + description : text

    padding: Theme.space8
    leftPadding: Theme.space12
    rightPadding: Theme.space12
    topPadding: Theme.space8
    bottomPadding: Theme.space8
    implicitWidth: Math.max(240, contentItem.implicitWidth + leftPadding + rightPadding)
    implicitHeight: Math.max(64, contentItem.implicitHeight + topPadding + bottomPadding)
    Accessible.name: accessibleText
    Accessible.description: description

    contentItem: RowLayout {
        spacing: Theme.space8

        Text {
            renderType: Text.NativeRendering
            objectName: "commandLinkMark"
            text: control.commandMark
            color: control.enabled ? control.commandMarkColor : Theme.dimText
            font.family: Theme.fontFamily
            font.pixelSize: Theme.xxlFontSize
            font.weight: Font.DemiBold
            verticalAlignment: Text.AlignVCenter
            Layout.alignment: Qt.AlignVCenter
            Layout.preferredWidth: Theme.space16
        }

        ColumnLayout {
            spacing: Theme.space2
            Layout.fillWidth: true
            Layout.alignment: Qt.AlignVCenter

            Text {
                renderType: Text.NativeRendering
                objectName: "commandLinkTitle"
                Layout.fillWidth: true
                text: control.text
                color: control.ink
                font.family: control.font.family
                font.pixelSize: Theme.mdFontSize
                font.weight: Font.DemiBold
                elide: Text.ElideRight
                textFormat: Text.PlainText
            }

            Text {
                renderType: Text.NativeRendering
                objectName: "commandLinkDescription"
                Layout.fillWidth: true
                visible: control.description.length > 0
                text: control.description
                color: control.enabled ? control.descriptionColor : Theme.dimText
                font.family: Theme.fontFamily
                font.pixelSize: Theme.xsFontSize
                wrapMode: Text.Wrap
                textFormat: Text.PlainText
            }
        }
    }
}
