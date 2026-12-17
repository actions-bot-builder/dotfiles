pragma ComponentBehavior: Bound

import QtQuick
import QtQml

// QML counterpart of CommonQt::SearchListController. Hosts connect the
// search/list Keys.onPressed handlers to handleSearchKey()/handleListKey();
// this keeps key routing explicit and works with TextField, ListView, and
// application-specific Quick controls without installing a native event filter.
QtObject {
    id: control

    property var searchField: null
    property var listView: null
    property var inlineCompleter: null
    property var searchSources: []
    property var _activeSearchField: null

    property bool searchNavigationMovesSelection: true
    property bool focusListOnSearchNavigation: true
    property bool listUpToSearch: true
    property bool activateOnEnterInSearch: true
    property bool activateOnEnterInList: true
    property bool flushSearchBeforeActivate: true
    property bool typeToSearch: true
    property bool tabFromSearchToList: true
    property bool tabFromListToSearch: true
    property bool selectFirstRowWhenFocusingList: false
    property bool extendSelectionWithShift: true

    property int selectionAnchorIndex: -1
    property var selectedIndices: []

    readonly property var activeSearch: _activeSearchField || searchField
    readonly property int firstVisibleIndex: rowCount() > 0 ? 0 : -1
    readonly property int currentOrFirstIndex: {
        if (!listView)
            return -1
        const current = Number(listView.currentIndex)
        return current >= 0 && current < rowCount() ? current : firstVisibleIndex
    }

    signal activated(int index, var modelData)
    signal searchFlushed()
    signal searchFocused()
    signal selectionRangeChanged(var indices)

    function rowCount() {
        if (!listView)
            return 0
        if (typeof listView.count === "number")
            return listView.count
        if (listView.model && typeof listView.model.count === "number")
            return listView.model.count
        if (Array.isArray(listView.model))
            return listView.model.length
        return 0
    }

    function modelDataAt(index) {
        if (!listView || !listView.model || index < 0)
            return undefined
        if (typeof listView.itemAtIndex === "function") {
            const delegate = listView.itemAtIndex(index)
            if (delegate && delegate.modelData !== undefined)
                return delegate.modelData
        }
        const model = listView.model
        if (typeof model.get === "function") {
            const row = model.get(index)
            return row && row.modelData !== undefined ? row.modelData : row
        }
        if (Array.isArray(model)) {
            const row = model[index]
            return row && row.modelData !== undefined ? row.modelData : row
        }
        return undefined
    }

    function addSearchSource(source) {
        if (!source)
            return false
        const next = searchSources.slice(0)
        if (next.indexOf(source) !== -1)
            return false
        next.push(source)
        searchSources = next
        if (source.activeFocus)
            _activeSearchField = source
        return true
    }

    function setActiveSearch(source) {
        if (source !== searchField && searchSources.indexOf(source) === -1)
            return false
        _activeSearchField = source
        return true
    }

    function focusList() {
        if (!listView)
            return
        if (selectFirstRowWhenFocusingList && Number(listView.currentIndex) < 0)
            selectRow(firstVisibleIndex, false)
        if (typeof listView.forceActiveFocus === "function")
            listView.forceActiveFocus(Qt.TabFocusReason)
    }

    function focusSearch() {
        const target = activeSearch
        if (!target)
            return false
        if (typeof target.forceActiveFocus === "function")
            target.forceActiveFocus(Qt.TabFocusReason)
        searchFocused()
        return true
    }

    function selectRow(index, extendSelection) {
        if (!listView || index < 0 || index >= rowCount())
            return false

        listView.currentIndex = index
        if (typeof listView.positionViewAtIndex === "function")
            listView.positionViewAtIndex(index, ListView.Contain)

        let next
        if (extendSelection && extendSelectionWithShift && selectionAnchorIndex >= 0) {
            const first = Math.min(selectionAnchorIndex, index)
            const last = Math.max(selectionAnchorIndex, index)
            next = []
            for (let row = first; row <= last; ++row)
                next.push(row)
        } else {
            selectionAnchorIndex = index
            next = [index]
        }
        selectedIndices = next
        selectionRangeChanged(next.slice(0))
        return true
    }

    function nextIndex(from, step) {
        const target = from + step
        return target >= 0 && target < rowCount() ? target : -1
    }

    function moveSelection(step, extendSelection) {
        if (!listView || rowCount() <= 0)
            return false
        const current = Number(listView.currentIndex)
        let target = (selectedIndices.indexOf(current) !== -1 || current > 0)
                && current >= 0 && current < rowCount()
                ? nextIndex(current, step) : firstVisibleIndex
        if (target < 0)
            target = current
        return selectRow(target, extendSelection)
    }

    function flushPendingSearch() {
        const target = activeSearch
        if (!target || typeof target.flushSearch !== "function")
            return false
        const didFlush = target.flushSearch()
        if (didFlush)
            searchFlushed()
        return didFlush
    }

    function activateCurrent() {
        const index = currentOrFirstIndex
        if (index < 0)
            return false
        activated(index, modelDataAt(index))
        return true
    }

    function isPlainActivation(event) {
        const disallowed = Qt.ControlModifier | Qt.AltModifier | Qt.MetaModifier
        return (event.modifiers & disallowed) === 0
    }

    function accept(event) {
        event.accepted = true
        return true
    }

    function handleSearchKey(event) {
        if (!event || !activeSearch)
            return false
        const key = event.key

        if (tabFromSearchToList && (key === Qt.Key_Tab || key === Qt.Key_Backtab)) {
            if (key === Qt.Key_Tab && inlineCompleter
                    && String(inlineCompleter.ghostText || "").length > 0)
                return false
            focusList()
            return accept(event)
        }

        if (searchNavigationMovesSelection && (key === Qt.Key_Up || key === Qt.Key_Down)) {
            moveSelection(key === Qt.Key_Down ? 1 : -1,
                          (event.modifiers & Qt.ShiftModifier) !== 0)
            if (focusListOnSearchNavigation)
                focusList()
            return accept(event)
        }

        if (activateOnEnterInSearch
                && (key === Qt.Key_Return || key === Qt.Key_Enter)
                && isPlainActivation(event)) {
            if (flushSearchBeforeActivate)
                flushPendingSearch()
            activateCurrent()
            return accept(event)
        }
        return false
    }

    function handleListKey(event) {
        if (!event || !listView)
            return false
        const key = event.key

        if (tabFromListToSearch && (key === Qt.Key_Tab || key === Qt.Key_Backtab)) {
            focusSearch()
            return accept(event)
        }

        if (listUpToSearch && key === Qt.Key_Up && currentOrFirstIndex === firstVisibleIndex
                && firstVisibleIndex >= 0) {
            focusSearch()
            return accept(event)
        }

        if (key === Qt.Key_Up || key === Qt.Key_Down) {
            moveSelection(key === Qt.Key_Down ? 1 : -1,
                          (event.modifiers & Qt.ShiftModifier) !== 0)
            return accept(event)
        }

        if (activateOnEnterInList
                && (key === Qt.Key_Return || key === Qt.Key_Enter)
                && isPlainActivation(event)) {
            if (flushSearchBeforeActivate)
                flushPendingSearch()
            activateCurrent()
            return accept(event)
        }

        const forbidden = Qt.ControlModifier | Qt.AltModifier | Qt.MetaModifier
        const typed = String(event.text || "")
        if (typeToSearch && activeSearch && typed.length === 1 && typed !== " "
                && (event.modifiers & forbidden) === 0) {
            activeSearch.forceActiveFocus(Qt.OtherFocusReason)
            activeSearch.text = String(activeSearch.text || "") + typed
            if (typeof activeSearch.cursorPosition === "number")
                activeSearch.cursorPosition = activeSearch.text.length
            return accept(event)
        }
        return false
    }

    onSearchFieldChanged: {
        if (searchField && searchSources.indexOf(searchField) === -1)
            searchSources = [searchField].concat(searchSources)
        if (!_activeSearchField)
            _activeSearchField = searchField
    }

}
