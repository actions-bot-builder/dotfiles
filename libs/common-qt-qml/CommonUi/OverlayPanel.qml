import QtQuick
import QtQuick.Layouts

// Full-parent modal overlay with a centered card. It closes from the backdrop
// or Escape, and resizes with the parent.
Item {
    id: control

    default property alias contentData: panelContent.data
    property string headerText: ""
    property bool dismissOnOutsideClick: true
    property bool closeOnEscape: true
    signal closed()

    visible: false
    anchors.fill: parent
    z: 1000

    function showOver() {
        control.visible = true
        control.forceActiveFocus()
    }

    function closePopup() {
        if (!control.visible)
            return false
        control.visible = false
        control.closed()
        return true
    }

    Keys.onEscapePressed: function(event) {
        if (closeOnEscape) {
            event.accepted = true
            closePopup()
        }
    }

    Rectangle {
        anchors.fill: parent
        color: Qt.rgba(0, 0, 0, 0.62)

        // Dismissing the overlay is not a pointer affordance; the backdrop keeps
        // the arrow cursor.
        // click-cursor: exempt
        MouseArea {
            anchors.fill: parent
            enabled: control.dismissOnOutsideClick
            onClicked: control.closePopup()
        }
    }

    Rectangle {
        id: panel
        anchors.centerIn: parent
        width: Math.min(parent.width - Theme.space32, Tokens.popoverToastMaxWidth + Theme.space48)
        height: Math.min(parent.height - Theme.space32, panelLayout.implicitHeight + 2 * Theme.padding)
        radius: Theme.cardRadius
        color: Theme.surface
        border.width: Tokens.geometryBorderWidth
        border.color: Theme.border
        clip: true

        ColumnLayout {
            id: panelLayout
            anchors.fill: parent
            anchors.margins: Theme.padding
            spacing: Theme.space8

            Label {
                Layout.fillWidth: true
                visible: control.headerText.length > 0
                text: control.headerText
                textStyle: "section"
                wrapMode: Text.Wrap
            }

            Item {
                id: panelContent
                Layout.fillWidth: true
                Layout.fillHeight: true
                implicitWidth: childrenRect.width
                implicitHeight: childrenRect.height

                MouseArea {
                    anchors.fill: parent
                    acceptedButtons: Qt.NoButton
                }
            }
        }
    }
}
