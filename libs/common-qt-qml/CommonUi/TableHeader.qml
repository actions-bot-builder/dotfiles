import QtQuick

// `applyTableStyle()`'s header strip: @table-header-bg, the 2px white gradient
// along the top edge, a 1px hairline at the bottom, and the height the C++
// style fixes for the header font (`max(18, fontMetrics.height + 4)`). Pages
// that draw their own columns put them in the default content item instead of
// repeating the chrome and a fixed tall height.
Item {
    id: control

    default property alias content: contentItem.data
    /// Measured from the header font, exposed so a page can align a matching
    /// editor row without guessing the metric.
    readonly property real labelHeight: labelMetrics.height

    // One line of header text plus the style's 4px, with its 18px floor. The
    // shared fixed height was 28px, which left 6px of padding above and below a
    // 12px label and read as an oversized header.
    implicitWidth: contentItem.childrenRect.width
    implicitHeight: Math.max(18, Math.ceil(labelHeight) + 4)
    height: implicitHeight

    Rectangle {
        anchors.fill: parent
        color: Theme.tableHeaderBg
    }

    // CE_HeaderSection: a 2px white gradient along the top edge.
    Rectangle {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        height: 2
        gradient: Gradient {
            GradientStop { position: 0.0; color: Qt.rgba(1, 1, 1, 0.16) }
            GradientStop { position: 1.0; color: "transparent" }
        }
    }

    Item {
        id: contentItem
        anchors.fill: parent
    }

    TextMetrics {
        id: labelMetrics
        font.family: Theme.fontFamily
        font.pixelSize: Theme.smFontSize
        font.weight: Font.DemiBold
        text: "Ag"
    }

    Rectangle {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        height: 1
        color: Theme.tableHeaderBorder
    }
}
