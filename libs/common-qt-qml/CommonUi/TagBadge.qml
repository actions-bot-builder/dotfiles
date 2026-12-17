import QtQuick

// A tag pill: `CommonUi::createTagBadge()`'s label with its palette swapped for
// the tag's own colours, which is data (`getTagStyle()`), not a theme role.
// Xs bold ink on the tag fill, 8/2 padding, one step tighter radius than the
// panel it sits on.
Rectangle {
    id: root

    property string text
    /// The tag's own fill and ink, supplied by the caller's tag table.
    property color fillColor: Theme.raised
    property color inkColor: Theme.text

    implicitWidth: label.implicitWidth + 2 * Tokens.badgeTagPaddingX
    implicitHeight: label.implicitHeight + 2 * Tokens.badgeTagPaddingY
    radius: Math.max(0, Theme.radius - 1)
    color: root.fillColor

    // drawInsetShadow(): the shared panel shade, at the quiet strength the tag
    // pill uses. Slint has no shadow primitive, so the four bands are drawn.
    Item {
        anchors.fill: parent
        clip: true

        Rectangle {
            width: parent.width
            height: Math.min(5, parent.height / 2)
            gradient: Gradient {
                GradientStop { position: 0.0; color: Qt.rgba(0, 0, 0, 0.06) }
                GradientStop { position: 1.0; color: "transparent" }
            }
        }
        Rectangle {
            width: parent.width
            y: parent.height - Math.min(10, parent.height / 2)
            height: Math.min(10, parent.height / 2)
            gradient: Gradient {
                GradientStop { position: 0.0; color: "transparent" }
                GradientStop { position: 1.0; color: Qt.rgba(0, 0, 0, 0.10) }
            }
        }
    }

    // The C++ badge is a QLabel with 8/2 contents margins and left-aligned
    // text: the tag ink starts at the padding, not at the pill's centre.
    Text {
        renderType: Text.NativeRendering
        id: label
        anchors.left: parent.left
        anchors.leftMargin: Tokens.badgeTagPaddingX
        anchors.verticalCenter: parent.verticalCenter
        text: root.text
        color: root.inkColor
        font.family: Theme.fontFamily
        font.pixelSize: Theme.xsFontSize
        font.weight: Font.Bold
    }
}
