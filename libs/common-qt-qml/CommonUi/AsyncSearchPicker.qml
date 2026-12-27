pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls as QQC
import QtQuick.Layouts
import QtQml
import QtQml.Models

// Asynchronous query-and-pick surface. The host supplies queryHandler(query,
// done); done accepts (results, error). A monotonically increasing request id
// discards results from superseded requests.
Item {
    id: control

    property alias searchField: searchField
    property alias resultList: resultList
    property alias gridResultView: gridView
    property var queryHandler: null
    property Component itemDelegate: null
    property var keyExtractor: null
    property var thumbnailRequest: null
    property var selectionHandler: null
    property var activatedHandler: null
    property var inlineCompleter: null
    property var searchSources: []
    property var _activeSearchSource: null
    property var results: []
    property var _thumbnailSources: ({})

    property string keyRole: "key"
    property string titleRole: "title"
    property string subtitleRole: "subtitle"
    property string thumbnailRole: "thumbnail"
    property string searchPlaceholder: qsTr("Search…")
    property string busyText: ""
    property string emptyText: qsTr("No results.")
    property string statusText: ""
    property string preferredKey: ""
    property int debounceInterval: 350
    property int iconWidth: 44
    property int iconHeight: 60
    property int gridCellWidth: 132
    property int gridCellHeight: 168
    property bool searchVisible: true
    property bool gridMode: false
    property bool focusListOnSearchNavigation: true

    property int _requestId: 0
    property bool _suppressSelectionChanged: false
    property bool _modelSyncPending: false
    property int _modelRevision: 0
    property int currentRow: -1

    readonly property int resultCount: results.length
    readonly property var currentItem: currentRow >= 0 && currentRow < results.length
                                       ? results[currentRow] : undefined
    readonly property string selectedKey: currentItem === undefined ? "" : keyOf(currentItem)
    readonly property bool searchPending: debounceTimer.running
    readonly property var activeSearchSource: _activeSearchSource || searchField

    signal selectionChanged(var item)
    signal itemActivated(var item)

    implicitWidth: 360
    implicitHeight: 320

    function itemText(value, role) {
        if (value === undefined || value === null)
            return ""
        if (typeof value === "object" && value[role] !== undefined)
            return String(value[role])
        return String(value)
    }

    function itemThumbnail(value) {
        return value !== undefined && value !== null && typeof value === "object"
                ? (value[thumbnailRole] || "") : ""
    }

    function keyOf(value) {
        if (typeof keyExtractor === "function") {
            const extracted = keyExtractor(value)
            return extracted === undefined || extracted === null ? "" : String(extracted)
        }
        if (value !== null && typeof value === "object" && value[keyRole] !== undefined)
            return String(value[keyRole])
        return ""
    }

    function thumbnailFor(key) {
        const normalized = String(key || "").toLocaleLowerCase()
        return normalized.length > 0 && _thumbnailSources[normalized]
                ? _thumbnailSources[normalized] : ""
    }

    function rowAt(index) {
        return index >= 0 && index < results.length ? results[index] : undefined
    }

    function setCurrentRow(row, notify) {
        const selected = row >= 0 && row < results.length ? row : -1
        const changed = selected !== currentRow
        const wasSuppressed = _suppressSelectionChanged
        _suppressSelectionChanged = true
        currentRow = selected
        resultList.currentIndex = selected
        gridView.currentIndex = selected
        _suppressSelectionChanged = wasSuppressed
        if (notify !== false && changed)
            notifySelection()
        return selected
    }

    function syncViewSelectionAfterModelChange() {
        const revision = ++_modelRevision
        _modelSyncPending = true
        Qt.callLater(function() {
            if (revision !== control._modelRevision)
                return
            control._suppressSelectionChanged = true
            resultList.currentIndex = control.currentRow
            gridView.currentIndex = control.currentRow
            control._suppressSelectionChanged = false
            control._modelSyncPending = false
        })
    }

    function notifySelection() {
        const value = currentItem
        selectionChanged(value)
        if (typeof selectionHandler === "function")
            selectionHandler(value)
    }

    function setStatusText(text) {
        statusText = String(text || "")
    }

    function setResults(values, preferred) {
        if (preferred !== undefined)
            preferredKey = String(preferred || "").trim()
        _suppressSelectionChanged = true
        _modelSyncPending = true
        results = Array.from(values || [])
        _thumbnailSources = ({})
        let row = -1
        if (preferredKey.length > 0) {
            const wanted = preferredKey.toLocaleLowerCase()
            for (let index = 0; index < results.length; ++index) {
                if (keyOf(results[index]).toLocaleLowerCase() === wanted) {
                    row = index
                    break
                }
            }
        } else if (results.length > 0) {
            row = 0
        }
        setCurrentRow(row, false)
        _suppressSelectionChanged = false
        syncViewSelectionAfterModelChange()
        statusText = results.length === 0 ? emptyText : ""
        requestThumbnails(results)
        notifySelection()
    }

    function setPreferredKey(key) {
        preferredKey = String(key || "").trim()
    }

    function clearResults() {
        ++_requestId
        debounceTimer.stop()
        _suppressSelectionChanged = true
        _modelSyncPending = true
        results = []
        _thumbnailSources = ({})
        setCurrentRow(-1, false)
        _suppressSelectionChanged = false
        syncViewSelectionAfterModelChange()
        setStatusText("")
        notifySelection()
    }

    function appendResults(values, error) {
        const incoming = Array.from(values || [])
        const wasEmpty = results.length === 0
        const start = results.length
        _suppressSelectionChanged = true
        _modelSyncPending = true
        results = results.concat(incoming)
        if (wasEmpty && results.length > 0) {
            let row = preferredKey.length > 0 ? indexOfKey(preferredKey, start) : 0
            setCurrentRow(row, false)
        } else if (preferredKey.length > 0 && currentRow < 0) {
            setCurrentRow(indexOfKey(preferredKey, start), false)
        }
        _suppressSelectionChanged = false
        syncViewSelectionAfterModelChange()

        if (String(error || "").length > 0 && results.length === 0)
            statusText = String(error)
        else if (results.length === 0)
            statusText = emptyText
        else
            statusText = ""

        requestThumbnails(incoming)
        if (wasEmpty)
            notifySelection()
    }

    function indexOfKey(key, startIndex) {
        const wanted = String(key || "").trim().toLocaleLowerCase()
        if (wanted.length === 0)
            return -1
        for (let index = Math.max(0, Number(startIndex) || 0); index < results.length; ++index) {
            if (keyOf(results[index]).toLocaleLowerCase() === wanted)
                return index
        }
        return -1
    }

    function requestThumbnails(values) {
        if (typeof thumbnailRequest !== "function")
            return
        for (const value of values) {
            const key = keyOf(value)
            if (key.length > 0)
                thumbnailRequest(value, key)
        }
    }

    function applyThumbnail(key, source) {
        const normalized = String(key || "").trim().toLocaleLowerCase()
        if (normalized.length === 0 || String(source || "").length === 0)
            return false
        const row = indexOfKey(normalized, 0)
        if (row < 0)
            return false
        const next = Object.assign({}, _thumbnailSources)
        next[normalized] = source
        _thumbnailSources = next
        return true
    }

    function queueSearch() {
        if (debounceInterval <= 0) {
            runQuery(queryText())
            return
        }
        debounceTimer.restart()
    }

    function searchNow() {
        runQuery(queryText())
    }

    function searchFor(query) {
        runQuery(query)
    }

    function queryText() {
        return activeSearchSource ? String(activeSearchSource.text || "") : ""
    }

    function runQuery(query) {
        debounceTimer.stop()
        const trimmed = String(query || "").trim()
        if (searchSources.length === 0 && trimmed.length === 0) {
            clearResults()
            return
        }
        if (typeof queryHandler !== "function")
            return

        const request = ++_requestId
        if (busyText.length > 0)
            statusText = busyText
        const done = function(values, error) {
            if (request !== control._requestId)
                return
            control._suppressSelectionChanged = true
            control._modelSyncPending = true
            control.results = Array.from(values || [])
            control._thumbnailSources = ({})
            let row = -1
            if (control.preferredKey.length > 0) {
                row = control.indexOfKey(control.preferredKey, 0)
            } else if (control.results.length > 0) {
                row = 0
            }
            control.setCurrentRow(row, false)
            control._suppressSelectionChanged = false
            control.syncViewSelectionAfterModelChange()
            if (String(error || "").length > 0)
                control.statusText = String(error)
            else if (control.results.length === 0)
                control.statusText = control.emptyText
            else
                control.statusText = ""
            control.requestThumbnails(control.results)
            control.notifySelection()
        }

        try {
            const returned = queryHandler(trimmed, done)
            if (returned && typeof returned.then === "function") {
                returned.then(function(response) {
                    if (response && !Array.isArray(response)
                            && (response.results !== undefined || response.error !== undefined))
                        done(response.results, response.error)
                    else
                        done(response, "")
                }, function(error) { done([], String(error)) })
            }
        } catch (error) {
            done([], String(error))
        }
    }

    function addSearchSource(source) {
        if (!source || searchSources.indexOf(source) !== -1)
            return false
        searchSources = searchSources.concat([source])
        if (searchSources.length === 1)
            searchField.visible = false
        if (!_activeSearchSource)
            _activeSearchSource = source
        return true
    }

    function setActiveSearchSource(source) {
        if (source !== searchField && searchSources.indexOf(source) === -1)
            return false
        _activeSearchSource = source
        return true
    }

    function activateIndex(index) {
        if (index < 0 || index >= results.length)
            return false
        setCurrentRow(index, false)
        const value = results[index]
        itemActivated(value)
        if (typeof activatedHandler === "function")
            activatedHandler(value)
        return true
    }

    function activateCurrent() {
        return activateIndex(currentRow)
    }

    function activateCurrentOrFirst() {
        return activateIndex(currentRow >= 0 ? currentRow : 0)
    }

    function handleSearchKey(source, event) {
        if (!source || !event)
            return false
        setActiveSearchSource(source)
        if (event.key === Qt.Key_Tab || event.key === Qt.Key_Backtab) {
            if (source === searchField && inlineCompleter
                    && String(inlineCompleter.ghostText || "").length > 0)
                return false
            activeResultView().forceActiveFocus(Qt.TabFocusReason)
            return acceptKey(event)
        }
        if (event.key === Qt.Key_Up || event.key === Qt.Key_Down) {
            const direction = event.key === Qt.Key_Down ? 1 : -1
            const row = currentRow < 0 ? 0 : Math.max(0, Math.min(results.length - 1, currentRow + direction))
            setCurrentRow(row)
            if (focusListOnSearchNavigation)
                activeResultView().forceActiveFocus(Qt.TabFocusReason)
            return acceptKey(event)
        }
        if ((event.key === Qt.Key_Return || event.key === Qt.Key_Enter)
                && (event.modifiers & (Qt.ControlModifier | Qt.AltModifier | Qt.MetaModifier)) === 0) {
            searchNow()
            activateCurrentOrFirst()
            return acceptKey(event)
        }
        return false
    }

    function activeResultView() {
        return gridMode ? gridView : resultList
    }

    function handleListKey(event) {
        if (!event)
            return false
        if (event.key === Qt.Key_Tab || event.key === Qt.Key_Backtab) {
            activeSearchSource.forceActiveFocus(Qt.TabFocusReason)
            return acceptKey(event)
        }
        if (event.key === Qt.Key_Up && currentRow <= 0) {
            activeSearchSource.forceActiveFocus(Qt.TabFocusReason)
            return acceptKey(event)
        }
        if ((event.key === Qt.Key_Return || event.key === Qt.Key_Enter)
                && (event.modifiers & (Qt.ControlModifier | Qt.AltModifier | Qt.MetaModifier)) === 0) {
            activateCurrentOrFirst()
            return acceptKey(event)
        }
        if (event.key === Qt.Key_Up || event.key === Qt.Key_Down
                || event.key === Qt.Key_Left || event.key === Qt.Key_Right) {
            if (results.length === 0)
                return acceptKey(event)
            let step = event.key === Qt.Key_Up || event.key === Qt.Key_Left ? -1 : 1
            if (gridMode && (event.key === Qt.Key_Up || event.key === Qt.Key_Down)) {
                const columns = Math.max(1, Math.floor(gridView.width / gridView.cellWidth))
                step *= columns
            }
            const row = currentRow < 0
                    ? (step < 0 ? results.length - 1 : 0)
                    : Math.max(0, Math.min(results.length - 1, currentRow + step))
            setCurrentRow(row)
            return acceptKey(event)
        }
        const forbidden = Qt.ControlModifier | Qt.AltModifier | Qt.MetaModifier
        const typed = String(event.text || "")
        if (typed.length > 0 && typed !== " " && (event.modifiers & forbidden) === 0) {
            activeSearchSource.text = String(activeSearchSource.text || "") + typed
            if (typeof activeSearchSource.cursorPosition === "number")
                activeSearchSource.cursorPosition = activeSearchSource.text.length
            activeSearchSource.forceActiveFocus(Qt.OtherFocusReason)
            queueSearch()
            return acceptKey(event)
        }
        return false
    }

    function acceptKey(event) {
        event.accepted = true
        return true
    }

    onCurrentRowChanged: {
        if (!_suppressSelectionChanged) {
            resultList.currentIndex = currentRow
            gridView.currentIndex = currentRow
            notifySelection()
        }
    }
    onGridModeChanged: {
        const view = activeResultView()
        if (view.currentIndex !== currentRow)
            view.currentIndex = currentRow
    }
    onDebounceIntervalChanged: {
        if (debounceInterval <= 0)
            debounceTimer.stop()
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: Tokens.space8

        SearchField {
            id: searchField
            Layout.fillWidth: true
            visible: control.searchVisible && control.searchSources.length === 0
            placeholderText: control.searchPlaceholder
            debounceMs: 0
            onSearchQueued: control.queueSearch()
            Keys.onPressed: event => control.handleSearchKey(searchField, event)
        }

        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true
            implicitHeight: 180

            ListView {
                id: resultList
                anchors.fill: parent
                visible: !control.gridMode
                clip: true
                model: control.results
                currentIndex: control.currentRow
                keyNavigationEnabled: false
                delegate: control.itemDelegate ? control.itemDelegate : defaultResultDelegate
                onCurrentIndexChanged: {
                    if (visible && !control._suppressSelectionChanged && !control._modelSyncPending
                            && currentIndex !== control.currentRow)
                        control.setCurrentRow(currentIndex)
                }
                Keys.onPressed: event => control.handleListKey(event)
            }

            GridView {
                id: gridView
                anchors.fill: parent
                visible: control.gridMode
                clip: true
                cellWidth: control.gridCellWidth
                cellHeight: control.gridCellHeight
                model: control.results
                currentIndex: control.currentRow
                keyNavigationEnabled: false
                delegate: control.itemDelegate ? control.itemDelegate : defaultResultDelegate
                onCurrentIndexChanged: {
                    if (visible && !control._suppressSelectionChanged && !control._modelSyncPending
                            && currentIndex !== control.currentRow)
                        control.setCurrentRow(currentIndex)
                }
                Keys.onPressed: event => control.handleListKey(event)
            }
        }

        Label {
            Layout.fillWidth: true
            visible: control.statusText.length > 0
            text: control.statusText
            color: Theme.dimText
            wrapMode: Text.Wrap
            textFormat: Text.PlainText
        }
    }

    Component {
        id: defaultResultDelegate

        QQC.ItemDelegate {
            id: rowDelegate
            required property var modelData
            required property int index

            width: control.gridMode ? control.gridCellWidth : resultList.width
            height: control.gridMode ? control.gridCellHeight : Math.max(control.iconHeight + Tokens.space8, 64)
            highlighted: index === control.currentRow
            contentItem: RowLayout {
                spacing: Tokens.space8

                Image {
                    Layout.preferredWidth: control.gridMode ? control.gridCellWidth - Tokens.space12
                                                              : control.iconWidth
                    Layout.preferredHeight: control.gridMode ? control.gridCellHeight - Tokens.space40
                                                               : control.iconHeight
                    source: control.thumbnailFor(control.keyOf(rowDelegate.modelData))
                            || control.itemThumbnail(rowDelegate.modelData)
                    fillMode: Image.PreserveAspectFit
                    visible: source.toString().length > 0
                    asynchronous: true
                }

                ColumnLayout {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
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
                        maximumLineCount: control.gridMode ? 2 : 1
                        wrapMode: control.gridMode ? Text.Wrap : Text.NoWrap
                    }

                    Text {
                        renderType: Text.NativeRendering
                        Layout.fillWidth: true
                        visible: !control.gridMode && control.itemText(rowDelegate.modelData,
                                                                         control.subtitleRole).length > 0
                        text: control.itemText(rowDelegate.modelData, control.subtitleRole)
                        color: Theme.dimText
                        font.family: Theme.fontFamily
                        font.pixelSize: Theme.xsFontSize
                        elide: Text.ElideRight
                    }
                }
            }

            onClicked: control.setCurrentRow(index)

            MouseArea {
                anchors.fill: parent
                acceptedButtons: Qt.LeftButton
                cursorShape: Qt.PointingHandCursor
                onClicked: control.setCurrentRow(rowDelegate.index)
                onDoubleClicked: control.activateIndex(rowDelegate.index)
            }
        }
    }

    Timer {
        id: debounceTimer
        interval: Math.max(0, control.debounceInterval)
        repeat: false
        onTriggered: control.runQuery(control.queryText())
    }

    Instantiator {
        model: control.searchSources

        delegate: Connections {
            required property var modelData
            target: modelData
            ignoreUnknownSignals: true

            function onTextChanged() {
                control._activeSearchSource = modelData
                control.queueSearch()
            }

            function onAccepted() {
                control._activeSearchSource = modelData
                control.searchNow()
                control.activateCurrentOrFirst()
            }

            function onActiveFocusChanged() {
                if (modelData && modelData.activeFocus)
                    control._activeSearchSource = modelData
            }
        }
    }

    Component.onDestruction: {
        ++_requestId
        ++_modelRevision
    }
}
