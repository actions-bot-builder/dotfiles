pragma ComponentBehavior: Bound

import QtQml

// Value history for routes, selections, or view descriptions. Hosts own their
// input events and call goBack()/goForward() or navigate(forward).
QtObject {
    id: control

    property int maxEntries: 100
    property var comparator: null
    property var _entries: []
    property int _currentIndex: -1

    readonly property var history: _entries.slice(0)
    readonly property int currentIndex: _currentIndex
    readonly property var currentEntry: _currentIndex >= 0 && _currentIndex < _entries.length
                                        ? _entries[_currentIndex] : undefined
    readonly property bool canGoBack: _currentIndex > 0
    readonly property bool canGoForward: _currentIndex >= 0 && _currentIndex < _entries.length - 1

    signal changed()
    signal currentChanged(var entry)

    function setMaxEntries(limit) {
        maxEntries = limit
    }

    function setComparator(valueComparator) {
        comparator = valueComparator
    }

    function samePlace(left, right) {
        return typeof comparator === "function" ? Boolean(comparator(left, right)) : left === right
    }

    function trimHistory() {
        const limit = Math.max(1, Math.trunc(Number(maxEntries) || 1))
        if (maxEntries !== limit) {
            maxEntries = limit
            return
        }

        const removeCount = _entries.length - limit
        if (removeCount <= 0)
            return

        _entries = _entries.slice(removeCount)
        if (_currentIndex >= 0)
            _currentIndex = Math.max(0, _currentIndex - removeCount)
    }

    function record(entry) {
        if (_currentIndex >= 0 && _currentIndex < _entries.length
                && samePlace(_entries[_currentIndex], entry))
            return

        const next = _entries.slice(0, _currentIndex + 1)
        next.push(entry)
        const limit = Math.max(1, Math.trunc(Number(maxEntries) || 1))
        while (next.length > limit)
            next.shift()
        _entries = next
        _currentIndex = next.length - 1
        changed()
        currentChanged(currentEntry)
    }

    function goBack() {
        if (!canGoBack)
            return undefined
        --_currentIndex
        changed()
        currentChanged(currentEntry)
        return currentEntry
    }

    function goForward() {
        if (!canGoForward)
            return undefined
        ++_currentIndex
        changed()
        currentChanged(currentEntry)
        return currentEntry
    }

    function navigate(forward) {
        return forward ? goForward() : goBack()
    }

    function clear() {
        _entries = []
        _currentIndex = -1
        changed()
    }

    onMaxEntriesChanged: trimHistory()
}
