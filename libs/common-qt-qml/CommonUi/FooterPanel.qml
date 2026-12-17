import QtQuick

// FooterPanel: the status strip along the bottom of an app window. A left and a
// right group of content on the panel surface, with the hairline dividers the
// C++ panel draws.
//
//   FooterPanel {
//       Label { text: "Media" }              // default: the left group
//       rightContent: Row { Button { ... } } // the right group
//   }
//
// The panel positions both groups itself (the C++ class hands out
// leftLayout()/rightLayout()), so content added here does not need anchors.
Item {
    id: panel

    /// Children added to the instance land in the left group.
    default property alias leftContent: leftRow.data
    /// Assign a Row (or any Item) to fill the right group.
    property Item rightContent: null

    /// Divider between the last left item and the right group.
    property bool leftDividerVisible: false
    /// Divider before the right group's items.
    property bool rightDividerVisible: false

    implicitHeight: Theme.controlHeight + 2

    function addLeftDivider() { leftDividerVisible = true }
    function addRightDivider() { rightDividerVisible = true }

    // The assigned group is a plain property: adopt it into the right Row.
    onRightContentChanged: if (rightContent) rightContent.parent = rightRow
    Component.onCompleted: if (rightContent) rightContent.parent = rightRow

    Rectangle {
        anchors.fill: parent
        color: Theme.surface
        radius: Theme.radius

        // drawInsetShadow(): the panel shade the footer strip carries. The
        // top band is the dark fade the C++ panel paints at its edge, not a
        // lighter hairline.
        Item {
            anchors.fill: parent
            clip: true

            Rectangle {
                width: parent.width
                height: Math.min(5, parent.height / 2)
                gradient: Gradient {
                    GradientStop { position: 0.0; color: Qt.rgba(0, 0, 0, 0.09) }
                    GradientStop { position: 1.0; color: "transparent" }
                }
            }
            Rectangle {
                width: parent.width
                y: parent.height - Math.min(10, parent.height / 2)
                height: Math.min(10, parent.height / 2)
                gradient: Gradient {
                    GradientStop { position: 0.0; color: "transparent" }
                    GradientStop { position: 1.0; color: Qt.rgba(0, 0, 0, 0.11) }
                }
            }
        }
    }

    Row {
        id: leftRow

        anchors.left: parent.left
        anchors.verticalCenter: parent.verticalCenter
        anchors.leftMargin: Theme.smallPadding
        spacing: Theme.smallPadding

        height: panel.height
    }

    // The divider between the two groups, drawn where the C++ panel puts it.
    Rectangle {
        anchors.right: rightRow.left
        anchors.rightMargin: Theme.smallPadding
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        anchors.topMargin: 3
        anchors.bottomMargin: 3
        width: 1
        color: Theme.borderSubtle
        visible: panel.leftDividerVisible || panel.rightDividerVisible
    }

    Row {
        id: rightRow

        anchors.right: parent.right
        anchors.verticalCenter: parent.verticalCenter
        anchors.rightMargin: Theme.smallPadding
        spacing: Theme.smallPadding

        height: panel.height
    }
}
