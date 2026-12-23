import QtQuick
import QtQuick.Controls as QQC

// A `SelectionPopupBox` as a popup: the C++ box is a `Qt::Popup` frame placed at
// the widget that opened it, so this one is opened with `openAt(x, y)` in the
// coordinates of its parent item, which is how a click reaches it:
//
//     TapHandler {
//         onTapped: (event) => {
//             const point = eventPoint.scenePosition
//             picker.openAt(point.x, point.y)
//         }
//     }
//
// `x` and `y` are the popup's top-left in the parent's coordinate system; the
// popup itself is placed there, not centred, so it appears where the pointer is
// the way the widget popup does.
QQC.Popup {
    id: popup

    property var items: []
    property var selectedItems: []
    property string heading: ""
    property string searchPlaceholder: qsTr("Search…")
    property bool singleSelection: false
    property bool showClearOption: false
    property string clearOptionLabel: qsTr("Clear")

    signal itemToggled(string item, bool selected)
    signal clearRequested()

    /// Opens with its top-left at `point` (parent coordinates), nudged back
    /// inside the parent when the point is too close to its right or bottom
    /// edge, the way a widget popup is clamped to the screen.
    function openAt(x, y) {
        const host = parent ? parent : null
        const limitX = host ? host.width : 0
        const limitY = host ? host.height : 0
        const width = contentItem ? contentItem.implicitWidth : 260
        const height = contentItem ? contentItem.implicitHeight : 200
        const left = limitX > 0 ? Math.max(0, Math.min(Math.round(x), limitX - width)) : Math.round(x)
        const top = limitY > 0 ? Math.max(0, Math.min(Math.round(y), limitY - height)) : Math.round(y)
        popup.x = left
        popup.y = top
        popup.open()
    }

    modal: true
    focus: true
    padding: 0
    closePolicy: QQC.Popup.CloseOnEscape | QQC.Popup.CloseOnPressOutside

    background: Item {}

    contentItem: SelectionPanel {
        items: popup.items
        selectedItems: popup.selectedItems
        title: popup.heading
        searchPlaceholder: popup.searchPlaceholder
        singleSelection: popup.singleSelection
        showClearOption: popup.showClearOption
        clearOptionLabel: popup.clearOptionLabel

        onItemToggled: (item, selected) => {
            popup.itemToggled(item, selected)
            if (popup.singleSelection)
                popup.close()
        }
        onClearRequested: {
            popup.clearRequested()
        }
    }
}
