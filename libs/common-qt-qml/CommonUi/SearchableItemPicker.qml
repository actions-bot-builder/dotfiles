pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls as QQC
import QtQuick.Layouts

// Static searchable selector corresponding to SearchableItemPickerDialog<T>.
// `filterPredicate(item, query)` and `itemDelegate` let callers keep their
// data model and row presentation in the application layer.
ChromeDialog {
    id: control

    property alias searchField: searchInput
    property alias resultList: resultList
    property alias acceptButton: selectButton
    property alias cancelButton: cancelButton
    property alias optionsData: optionsSlot.data

    property var items: []
    property var filteredItems: []
    property var filterPredicate: null
    property var keyExtractor: null
    property Component itemDelegate: null
    property string titleRole: "title"
    property string subtitleRole: "subtitle"
    property string searchPlaceholder: qsTr("Search...")
    property string selectText: qsTr("Select")
    property string cancelText: qsTr("Cancel")
    property int debounceInterval: 80
    property int currentRow: -1
    property var selectedItem: undefined
    property string selectedKey: ""
    property bool _suppressSelection: false

    signal selectionCommitted(var item, string key)

    heading: qsTr("Select item")
    width: 520
    height: 440

    function itemText(item, role) {
        if (item === undefined || item === null)
            return ""
        if (typeof item === "object" && item[role] !== undefined)
            return String(item[role])
        return String(item)
    }

    function keyOf(item) {
        if (typeof keyExtractor === "function") {
            const key = keyExtractor(item)
            return key === undefined || key === null ? "" : String(key)
        }
        return item !== null && typeof item === "object" && item.key !== undefined
                ? String(item.key) : ""
    }

    function refilter(query) {
        const term = String(query || "")
        const trimmed = term.trim()
        const next = []
        for (const item of items || []) {
            if (trimmed.length > 0 && typeof filterPredicate === "function"
                    && !filterPredicate(item, term))
                continue
            next.push(item)
        }

        _suppressSelection = true
        filteredItems = next
        currentRow = -1
        resultList.currentIndex = -1
        _suppressSelection = false
        selectButton.enabled = false
    }

    function setCurrentRow(row) {
        const next = row >= 0 && row < filteredItems.length ? row : -1
        const changed = currentRow !== next
        _suppressSelection = true
        currentRow = next
        resultList.currentIndex = next
        _suppressSelection = false
        selectButton.enabled = next >= 0
        return changed
    }

    function commitIndex(row) {
        if (row < 0 || row >= filteredItems.length)
            return false
        const item = filteredItems[row]
        selectedItem = item
        selectedKey = keyOf(item)
        selectionCommitted(item, selectedKey)
        accept()
        return true
    }

    function commitCurrent() {
        if (currentRow >= 0)
            return commitIndex(currentRow)
        return false
    }

    function handleSearchAccepted() {
        debounceTimer.stop()
        refilter(searchField.text)
        if (currentRow >= 0)
            commitCurrent()
        else if (filteredItems.length > 0)
            commitIndex(0)
    }

    onItemsChanged: Qt.callLater(function() { control.refilter(searchInput.text) })
    onCurrentRowChanged: {
        if (!_suppressSelection) {
            resultList.currentIndex = currentRow
            selectButton.enabled = currentRow >= 0
        }
    }

    contentItem: ColumnLayout {
        spacing: Tokens.space8

        SearchField {
            id: searchInput
            Layout.fillWidth: true
            debounceMs: 0
            placeholderText: control.searchPlaceholder
            onSearchQueued: debounceTimer.restart()
            onAccepted: control.handleSearchAccepted()
        }

        ListView {
            id: resultList
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            model: control.filteredItems
            currentIndex: control.currentRow
            keyNavigationEnabled: true
            delegate: control.itemDelegate ? control.itemDelegate : defaultItemDelegate

            onCurrentIndexChanged: {
                if (!control._suppressSelection && currentIndex !== control.currentRow)
                    control.setCurrentRow(currentIndex)
            }
            Keys.onPressed: event => {
                if (event.key === Qt.Key_Return || event.key === Qt.Key_Enter) {
                    if (!control.commitCurrent() && control.filteredItems.length > 0)
                        control.commitIndex(0)
                    event.accepted = true
                }
            }
        }

        Item {
            id: optionsSlot
            Layout.fillWidth: true
            implicitHeight: childrenRect.height
            visible: children.length > 0
        }
    }

    footer: RowLayout {
        spacing: Tokens.space8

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
            enabled: false
            onClicked: control.commitCurrent()
        }
    }

    Component {
        id: defaultItemDelegate

        QQC.ItemDelegate {
            id: rowDelegate
            required property var modelData
            required property int index

            width: resultList.width
            highlighted: index === control.currentRow
            contentItem: ColumnLayout {
                spacing: Tokens.space2

                Text {
                    renderType: Text.NativeRendering
                    Layout.fillWidth: true
                    text: control.itemText(rowDelegate.modelData, control.titleRole)
                    color: Theme.text
                    font.family: Theme.fontFamily
                    font.pixelSize: Theme.fontSize
                    font.weight: Theme.fontWeight
                    elide: Text.ElideRight
                }

                Text {
                    renderType: Text.NativeRendering
                    Layout.fillWidth: true
                    visible: control.itemText(rowDelegate.modelData, control.subtitleRole).length > 0
                    text: control.itemText(rowDelegate.modelData, control.subtitleRole)
                    color: Theme.dimText
                    font.family: Theme.fontFamily
                    font.pixelSize: Theme.xsFontSize
                    elide: Text.ElideRight
                }
            }

            onClicked: control.setCurrentRow(index)

            MouseArea {
                anchors.fill: parent
                acceptedButtons: Qt.LeftButton
                cursorShape: Qt.PointingHandCursor
                onClicked: control.setCurrentRow(rowDelegate.index)
                onDoubleClicked: control.commitIndex(rowDelegate.index)
            }
        }
    }

    Timer {
        id: debounceTimer
        interval: Math.max(0, control.debounceInterval)
        repeat: false
        onTriggered: control.refilter(searchInput.text)
    }

    Component.onCompleted: refilter("")
}
