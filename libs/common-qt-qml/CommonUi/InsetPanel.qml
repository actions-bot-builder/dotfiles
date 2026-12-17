pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts

// Compact inset surface for short rows of related controls. Content added as
// children is laid out horizontally with the same insets and spacing as the
// QWidget InsetPanel; addDivider() appends a themed vertical hairline.
Item {
    id: control

    default property alias contentData: contentRow.data
    readonly property alias contentLayout: contentRow

    readonly property int horizontalInset: Tokens.cardFooterPaddingX
    readonly property int verticalInset: Tokens.cardFooterPaddingY
    readonly property int contentSpacing: Tokens.cardFooterSpacing

    implicitHeight: Math.max(Theme.controlHeight, Theme.fontSize + 2 * verticalInset)
    implicitWidth: contentRow.implicitWidth + 2 * horizontalInset
    clip: true

    function addDivider() {
        return dividerComponent.createObject(contentRow)
    }

    Rectangle {
        objectName: "insetPanelBackground"
        anchors.fill: parent
        radius: Theme.cardRadius
        color: Theme.surface
        clip: true

        Rectangle {
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            height: Math.min(3, parent.height / 2)
            gradient: Gradient {
                GradientStop { position: 0.0; color: Qt.rgba(0, 0, 0, 0.08) }
                GradientStop { position: 1.0; color: "transparent" }
            }
        }

        Rectangle {
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            height: Math.min(3, parent.height / 2)
            gradient: Gradient {
                GradientStop { position: 0.0; color: "transparent" }
                GradientStop { position: 1.0; color: Qt.rgba(0, 0, 0, 0.08) }
            }
        }
    }

    RowLayout {
        id: contentRow

        anchors.fill: parent
        anchors.leftMargin: control.horizontalInset
        anchors.rightMargin: control.horizontalInset
        anchors.topMargin: control.verticalInset
        anchors.bottomMargin: control.verticalInset
        spacing: control.contentSpacing
    }

    Component {
        id: dividerComponent

        Rectangle {
            objectName: "insetPanelDivider"
            Layout.minimumWidth: Tokens.geometryBorderWidth
            Layout.maximumWidth: Tokens.geometryBorderWidth
            Layout.preferredWidth: Tokens.geometryBorderWidth
            Layout.fillHeight: true
            color: Qt.rgba(Theme.dimText.r, Theme.dimText.g, Theme.dimText.b, 0.6)
        }
    }
}
