pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts

// Search + list + detail layout. `model` accepts a JS array or a ListModel;
// array objects are matched against titleRole/subtitleRole by default.
Item {
    id: root

    property var model: []
    property string titleRole: "title"
    property string subtitleRole: "subtitle"
    property string searchPlaceholder: qsTr("Search…")
    property int debounceMs: 120
    property string statusFormat: qsTr("Showing %1 of %2")
    property int initialCurrentIndex: -1
    property string persistenceKey: ""
    property var filterFunction: null
    property var titleProvider: null
    property var subtitleProvider: null

    property alias searchText: search.text
    property alias searchField: search
    property alias listView: list
    property alias splitter: split
    property alias detailContent: detailHost.data
    default property alias contentData: detailHost.data

    readonly property int currentIndex: list.currentIndex >= 0 && list.currentIndex < visibleRows.length
                                        ? visibleRows[list.currentIndex].sourceIndex : -1
    readonly property var currentItem: currentIndex >= 0 ? itemAt(currentIndex) : null
    readonly property var visibleRows: filteredItems(appliedQuery)

    property string appliedQuery: ""

    signal filterChanged(string query)
    signal currentChanged(int index, var item)

    implicitWidth: 480
    implicitHeight: 320

    function modelCount() {
        if (!model)
            return 0
        if (typeof model.length === "number")
            return model.length
        if (typeof model.count === "number")
            return model.count
        return 0
    }

    function itemAt(index) {
        if (!model || index < 0 || index >= modelCount())
            return null
        return typeof model.get === "function" ? model.get(index) : model[index]
    }

    function rowTitle(item) {
        if (titleProvider)
            return String(titleProvider(item))
        const value = item && item[titleRole]
        return value === undefined || value === null ? "" : String(value)
    }

    function rowSubtitle(item) {
        if (subtitleProvider)
            return String(subtitleProvider(item))
        const value = item && item[subtitleRole]
        return value === undefined || value === null ? "" : String(value)
    }

    function filteredItems(query) {
        const result = []
        const normalized = String(query || "").trim().toLocaleLowerCase()
        for (let i = 0; i < modelCount(); ++i) {
            const item = itemAt(i)
            if (filterFunction) {
                if (filterFunction(item, query, i))
                    result.push({ item: item, sourceIndex: i })
            } else {
                const searchable = (rowTitle(item) + " " + rowSubtitle(item)).toLocaleLowerCase()
                if (normalized.length === 0 || searchable.indexOf(normalized) >= 0)
                    result.push({ item: item, sourceIndex: i })
            }
        }
        return result
    }

    function commitFilter(query) {
        appliedQuery = query
        filterChanged(query)
        if (list.currentIndex >= visibleRows.length)
            list.currentIndex = visibleRows.length > 0 ? visibleRows.length - 1 : -1
    }

    function selectSourceIndex(sourceIndex) {
        for (let i = 0; i < visibleRows.length; ++i) {
            if (visibleRows[i].sourceIndex === sourceIndex) {
                list.currentIndex = i
                return true
            }
        }
        return false
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: Theme.space8

        SearchField {
            id: search
            Layout.fillWidth: true
            placeholderText: root.searchPlaceholder
            debounceMs: root.debounceMs
            onSearchQueued: (query) => root.commitFilter(query)
        }

        SplitterView {
            id: split
            Layout.fillWidth: true
            Layout.fillHeight: true
            persistenceKey: root.persistenceKey

            Item {
                clip: true

                ColumnLayout {
                    anchors.fill: parent
                    spacing: Theme.space4

                    ListView {
                        id: list
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        clip: true
                        model: root.visibleRows
                        boundsBehavior: Flickable.StopAtBounds
                        currentIndex: root.initialCurrentIndex >= 0
                                      ? Math.min(root.initialCurrentIndex, count - 1) : -1
                        ScrollBar.vertical: ScrollBar {}

                        delegate: Item {
                            id: row
                            required property int index
                            required property var modelData
                            width: list.width
                            height: itemDelegate.implicitHeight

                            ListItem {
                                id: itemDelegate
                                anchors.left: parent.left
                                anchors.right: parent.right
                                title: root.rowTitle(row.modelData.item)
                                subtitle: root.rowSubtitle(row.modelData.item)
                                selected: row.index === list.currentIndex
                                alternate: row.index % 2 === 1
                                rowHeight: Theme.listRowHeightMedium
                            }

                            HoverHandler {
                                cursorShape: Qt.PointingHandCursor
                            }

                            TapHandler {
                                onTapped: list.currentIndex = row.index
                                onDoubleTapped: {
                                    list.currentIndex = row.index
                                    root.currentChanged(row.modelData.sourceIndex, row.modelData.item)
                                }
                            }
                        }

                        onCurrentIndexChanged: {
                            if (currentIndex >= 0 && currentIndex < root.visibleRows.length) {
                                const row = root.visibleRows[currentIndex]
                                root.currentChanged(row.sourceIndex, row.item)
                            }
                        }

                        Text {
                            renderType: Text.NativeRendering
                            anchors.centerIn: parent
                            visible: list.count === 0
                            text: qsTr("No matching items")
                            color: Theme.muted
                            font.family: Theme.fontFamily
                            font.pixelSize: Theme.smallFontSize
                        }
                    }

                    Text {
                        renderType: Text.NativeRendering
                        Layout.fillWidth: true
                        horizontalAlignment: Text.AlignRight
                        visible: root.statusFormat.length > 0
                        text: root.statusFormat.length > 0
                              ? root.statusFormat.arg(root.visibleRows.length).arg(root.modelCount())
                              : ""
                        color: Theme.muted
                        font.family: Theme.fontFamily
                        font.pixelSize: Theme.xsFontSize
                    }
                }
            }

            Item {
                id: detailHost
                clip: true
            }
        }
    }

    Component.onCompleted: {
        if (initialCurrentIndex >= 0)
            selectSourceIndex(initialCurrentIndex)
        appliedQuery = search.text
    }
}
