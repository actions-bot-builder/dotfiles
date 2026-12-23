import QtQuick
import QtQuick.Layouts
import org.kde.kirigami as Kirigami

// Empty placeholder for lists, tables and dialogs. The caller owns the action
// and receives actionTriggered when it is activated.
Item {
    id: control

    property string title: ""
    property string message: ""
    property string iconName: ""
    property url iconSource: ""
    property string actionText: ""
    property bool centered: true
    property int contentWidth: 360
    signal actionTriggered()

    implicitWidth: content.implicitWidth
    implicitHeight: content.implicitHeight

    ColumnLayout {
        id: content
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.verticalCenter: control.centered ? parent.verticalCenter : undefined
        anchors.top: control.centered ? undefined : parent.top
        width: control.width > 0 ? Math.min(control.contentWidth, control.width) : control.contentWidth
        spacing: Tokens.space8

        Kirigami.Icon {
            Layout.alignment: Qt.AlignHCenter
            Layout.preferredWidth: Theme.space32
            Layout.preferredHeight: Theme.space32
            source: control.iconName.length > 0 ? control.iconName : control.iconSource
            visible: control.iconName.length > 0 || control.iconSource.toString().length > 0
            color: Theme.dimText
        }

        Label {
            Layout.fillWidth: true
            visible: control.title.length > 0
            text: control.title
            horizontalAlignment: Text.AlignHCenter
            textStyle: "section"
            wrapMode: Text.Wrap
        }

        Label {
            Layout.fillWidth: true
            visible: control.message.length > 0
            text: control.message
            horizontalAlignment: Text.AlignHCenter
            textStyle: "muted"
            wrapMode: Text.Wrap
        }

        Button {
            Layout.alignment: Qt.AlignHCenter
            visible: control.actionText.length > 0
            text: control.actionText
            variant: "accent"
            onClicked: control.actionTriggered()
        }
    }
}
