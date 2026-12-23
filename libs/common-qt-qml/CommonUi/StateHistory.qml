pragma ComponentBehavior: Bound

import QtQml

// Bounded snapshot undo/redo history. The caller owns the current state and
// applies the value returned from undo()/redo().
QtObject {
    id: control

    property int limit: 100
    property var comparator: null
    property var _undo: []
    property var _redo: []

    readonly property var undoEntries: _undo.slice(0)
    readonly property var redoEntries: _redo.slice(0)
    readonly property bool canUndo: _undo.length > 0
    readonly property bool canRedo: _redo.length > 0
    readonly property int undoCount: _undo.length
    readonly property int redoCount: _redo.length

    signal changed()

    function setLimit(value) {
        limit = value
    }

    function setComparator(valueComparator) {
        comparator = valueComparator
    }

    function sameState(left, right) {
        return typeof comparator === "function" ? Boolean(comparator(left, right)) : left === right
    }

    function normalizedLimit() {
        const nextLimit = Math.max(1, Math.trunc(Number(limit) || 1))
        if (limit !== nextLimit)
            limit = nextLimit
        return nextLimit
    }

    function trimmed(states) {
        const next = states.slice(0)
        const nextLimit = normalizedLimit()
        while (next.length > nextLimit)
            next.shift()
        return next
    }

    function push(state) {
        const nextUndo = _undo.slice(0)
        nextUndo.push(state)
        _undo = trimmed(nextUndo)
        _redo = []
        changed()
    }

    function pushIfChanged(state) {
        if (_undo.length > 0 && sameState(_undo[_undo.length - 1], state))
            return
        push(state)
    }

    function undo(currentState) {
        if (!canUndo)
            return currentState

        const nextUndo = _undo.slice(0)
        const previousState = nextUndo.pop()
        const nextRedo = _redo.slice(0)
        nextRedo.push(currentState)
        _undo = nextUndo
        _redo = trimmed(nextRedo)
        changed()
        return previousState
    }

    function redo(currentState) {
        if (!canRedo)
            return currentState

        const nextRedo = _redo.slice(0)
        const nextState = nextRedo.pop()
        const nextUndo = _undo.slice(0)
        nextUndo.push(currentState)
        _redo = nextRedo
        _undo = trimmed(nextUndo)
        changed()
        return nextState
    }

    function clear() {
        _undo = []
        _redo = []
        changed()
    }

    onLimitChanged: {
        const nextLimit = normalizedLimit()
        const nextUndo = trimmed(_undo)
        const nextRedo = trimmed(_redo)
        if (nextUndo.length !== _undo.length || nextRedo.length !== _redo.length) {
            _undo = nextUndo
            _redo = nextRedo
            changed()
        }
    }
}
