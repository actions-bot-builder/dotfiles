pragma ComponentBehavior: Bound
import QtQuick

// The body of `CommonUi::SelectionPopupBox`, without the popup window around
// it: a rounded card on the elevated surface, an optional section heading, a
// compact search field, then one 24px row per item. Rows carry the label at the
// left gutter and the @selection fill when chosen; the search box filters them
// live, which is what the C++ popup's `tagPopupSearch` does.
//
// It lives apart from `SelectionPopup` so pages and snapshots can render the
// panel inline - a Popup cannot be put in a layout.
Item {
    id: panel

    property var items: []
    property var selectedItems: []
    property string title: ""
    property string searchPlaceholder: ""
    /// Single choice closes the picker after a click; multi keeps it open.
    property bool singleSelection: false
    /// A trailing "Clear" row, as the filter popups carry.
    property bool showClearOption: false
    property string clearOptionLabel: "Clear"

    /// The items left after the search box has its say, in the caller's order.
    readonly property var visibleItems: {
        const query = search.text.trim().toLowerCase()
        if (query.length === 0)
            return items
        return items.filter(item => String(item).toLowerCase().indexOf(query) >= 0)
    }

    signal itemToggled(string item, bool selected)
    signal clearRequested()

    function isSelected(item) {
        for (let i = 0; i < selectedItems.length; ++i) {
            if (String(selectedItems[i]).toLowerCase() === String(item).toLowerCase())
                return true
        }
        return false
    }

    implicitWidth: 260
    implicitHeight: layout.implicitHeight + 2 * Theme.space8

    Rectangle {
        anchors.fill: parent
        radius: Theme.cardRadius
        color: Theme.surface
        border.width: 1
        border.color: Theme.border
    }

    Column {
        id: layout

        // SelectionPopupBox keeps its rows clear of the inset shade with an 8px
        // margin and 6px between them.
        x: Theme.space8
        y: Theme.space8
        width: parent.width - 2 * Theme.space8
        spacing: Theme.space6

        Label {
            width: parent.width
            visible: panel.title.length > 0
            text: panel.title
            textStyle: "section"
            leftPadding: 2
            elide: Text.ElideRight
        }

        TextField {
            id: search

            width: parent.width
            visible: panel.searchPlaceholder.length > 0
            compact: true
            placeholderText: panel.searchPlaceholder
        }

        Repeater {
            model: panel.visibleItems

            Rectangle {
                id: row
                required property var modelData

                width: layout.width
                height: 24
                radius: Theme.xsRadius
                color: panel.isSelected(row.modelData) ? Theme.selection
                                                   : rowArea.containsMouse ? Theme.rowHover
                                                                           : "transparent"

                Label {
                    anchors.left: parent.left
                    anchors.leftMargin: Theme.smallPadding
                    anchors.right: glyph.left
                    anchors.verticalCenter: parent.verticalCenter
                    text: row.modelData
                    elide: Text.ElideRight
                }

                // The chosen row carries a tick on the right, so a multiple
                // choice reads without relying on the fill alone.
                Text {
                    renderType: Text.NativeRendering
                    id: glyph

                    anchors.right: parent.right
                    anchors.rightMargin: Theme.smallPadding
                    anchors.verticalCenter: parent.verticalCenter
                    text: "✓"
                    visible: panel.isSelected(row.modelData)
                    color: Theme.accent
                    font.family: Theme.fontFamily
                    font.pixelSize: Theme.smFontSize
                }

                MouseArea {
                    id: rowArea

                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: panel.itemToggled(row.modelData, !panel.isSelected(row.modelData))
                }
            }
        }

        Label {
            width: parent.width
            visible: panel.showClearOption
            text: panel.clearOptionLabel
            textStyle: "muted"
            leftPadding: Theme.smallPadding
            height: 24
            verticalAlignment: Text.AlignVCenter
            MouseArea {
                anchors.fill: parent
                cursorShape: Qt.PointingHandCursor
                onClicked: panel.clearRequested()
            }
        }

        Label {
            width: parent.width
            visible: panel.visibleItems.length === 0
            text: qsTr("No matches")
            textStyle: "muted"
            leftPadding: Theme.smallPadding
            height: 24
            verticalAlignment: Text.AlignVCenter
        }
    }
}
