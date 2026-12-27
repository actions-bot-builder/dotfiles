import QtQuick

// `CommonUi::StandardListItemDelegate` as a component: a 36px row with the title
// over an optional subtitle, an optional trailing pill, a hairline under every
// row but the current one, and the selection fill instead of a leading swatch.
// The galleries used to draw this by hand, each with its own leading tile.
Rectangle {
    id: root

    property string title
    property string subtitle
    /// Optional trailing pill; an empty tag draws nothing, as the delegate does.
    property string tag
    property bool selected: false
    property bool alternate: false
    property bool error: false
    property int rowHeight: Theme.listRowHeightMedium
    /// Kept for callers that tint a row's pill; unused when `tag` is empty.
    property color accent: Theme.accent

    implicitHeight: rowHeight
    color: selected ? Theme.selection
         : (rowHover.hovered ? Theme.rowHover
                             : (alternate ? Theme.tableRowAlternateBg : Theme.surface))

    Text {
        renderType: Text.NativeRendering
        id: titleLabel

        x: Tokens.listPaddingHorizontal
        y: 3
        width: parent.width - 2 * Tokens.listPaddingHorizontal - (root.tag === "" ? 0 : 84)
        height: 18
        text: root.title
        color: root.error ? Theme.danger : Theme.text
        font.family: Theme.fontFamily
        font.pixelSize: Theme.fontSize
        font.weight: Theme.fontWeight
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
    }

    Text {
        renderType: Text.NativeRendering
        x: Tokens.listPaddingHorizontal
        y: parent.height - 20
        width: titleLabel.width
        height: 16
        visible: root.subtitle !== ""
        text: root.subtitle
        // The delegate inks the subtitle in the primary ink while the row is
        // current, and in the muted ink otherwise.
        color: root.selected ? Theme.text : Theme.muted
        font.family: Theme.fontFamily
        font.pixelSize: Theme.smallFontSize
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
    }

    Badge {
        visible: root.tag !== ""
        x: parent.width - Tokens.listPaddingHorizontal - 72
        y: (parent.height - height) / 2
        width: 72
        text: root.tag
        variant: root.selected ? "success" : "neutral"
    }

    // CE_ItemViewItem: the row hairline, absent under the current row.
    Rectangle {
        y: parent.height - 1
        width: parent.width
        height: 1
        visible: !root.selected
        color: Theme.borderSubtle
    }

    HoverHandler { id: rowHover }
}
