pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts

// Modal dialog around AsyncSearchPicker. Additional controls declared as
// children go into optionsContent, between the result list and dialog buttons.
ChromeDialog {
    id: control

    property alias picker: searchPicker
    property alias searchField: searchPicker.searchField
    property alias resultList: searchPicker.resultList
    property alias queryHandler: searchPicker.queryHandler
    property alias itemDelegate: searchPicker.itemDelegate
    property alias keyExtractor: searchPicker.keyExtractor
    property alias thumbnailRequest: searchPicker.thumbnailRequest
    property alias selectionHandler: searchPicker.selectionHandler
    property alias activatedHandler: searchPicker.activatedHandler
    property alias searchPlaceholder: searchPicker.searchPlaceholder
    property alias busyText: searchPicker.busyText
    property alias emptyText: searchPicker.emptyText
    property alias debounceInterval: searchPicker.debounceInterval
    property alias acceptButton: selectButton
    property alias cancelButton: cancelButton
    property Component optionsContent: null

    property string selectText: qsTr("Select")
    property string cancelText: qsTr("Cancel")

    readonly property var selectedItem: searchPicker.currentItem
    readonly property string selectedKey: searchPicker.selectedKey

    signal selectionCommitted(var item, string key)

    title: qsTr("Select item")
    heading: title
    width: 720
    height: 620

    function commitSelection() {
        if (searchPicker.currentRow < 0 || searchPicker.currentRow >= searchPicker.resultCount)
            return false

        const item = searchPicker.currentItem
        const key = searchPicker.selectedKey
        selectionCommitted(item, key)
        accept()
        return true
    }

    contentItem: ColumnLayout {
        spacing: Theme.space8

        AsyncSearchPicker {
            id: searchPicker
            Layout.fillWidth: true
            Layout.fillHeight: true
            focusListOnSearchNavigation: true
            onItemActivated: function(item) { control.commitSelection() }
        }

        Loader {
            id: optionsSlot
            Layout.fillWidth: true
            sourceComponent: control.optionsContent
            visible: item !== null
        }
    }

    footer: RowLayout {
        spacing: Theme.space8

        Item { Layout.fillWidth: true }

        Button {
            id: cancelButton
            text: control.cancelText
            compact: true
            variant: "flat"
            onClicked: control.reject()
        }

        Button {
            id: selectButton
            text: control.selectText
            compact: true
            variant: "primary"
            enabled: searchPicker.currentRow >= 0
                     && searchPicker.currentRow < searchPicker.resultCount
            onClicked: control.commitSelection()
        }
    }
}
