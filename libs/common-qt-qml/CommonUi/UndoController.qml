pragma ComponentBehavior: Bound

import QtQml

// Coordinates independent snapshot undo stacks. Each command owns its before
// and after values and an apply callback, so stacks can target unrelated data.
QtObject {
    id: control

    property var _stacks: []
    property string _activeContextId: ""

    readonly property string activeContextId: _activeContextId
    readonly property var contextIds: _stacks.map((entry) => entry.contextId)
    readonly property var activeStackState: stack(_activeContextId)
    readonly property bool canUndo: activeStackState !== null && activeStackState.canUndo
    readonly property bool canRedo: activeStackState !== null && activeStackState.canRedo
    readonly property string undoText: activeStackState && activeStackState.undoText.length > 0
        ? qsTr("Undo %1").arg(activeStackState.undoText) : qsTr("Undo")
    readonly property string redoText: activeStackState && activeStackState.redoText.length > 0
        ? qsTr("Redo %1").arg(activeStackState.redoText) : qsTr("Redo")

    signal activeStackChanged(string contextId)
    signal stackChanged(string contextId)
    signal stackRemoved(string contextId)
    signal snapshotApplied(string contextId, var snapshot, string operation)
    signal operationFailed(string contextId, string operation, string error)

    function stackIndex(contextId) {
        return _stacks.findIndex((entry) => entry.contextId === contextId)
    }

    function stackEntry(contextId) {
        const index = stackIndex(contextId)
        return index >= 0 ? _stacks[index] : null
    }

    // Returns a read-only snapshot of a named stack's public state.
    function stack(contextId) {
        const entry = stackEntry(contextId)
        if (!entry)
            return null

        const undoCommand = entry.undo.length > 0 ? entry.undo[entry.undo.length - 1] : null
        const redoCommand = entry.redo.length > 0 ? entry.redo[entry.redo.length - 1] : null
        return {
            contextId: entry.contextId,
            canUndo: entry.undo.length > 0,
            canRedo: entry.redo.length > 0,
            undoCount: entry.undo.length,
            redoCount: entry.redo.length,
            undoText: undoCommand ? undoCommand.text : "",
            redoText: redoCommand ? redoCommand.text : ""
        }
    }

    function normalizedLimit(value) {
        const number = Number(value)
        return Number.isFinite(number) ? Math.max(1, Math.trunc(number)) : 100
    }

    function publishEntry(contextId, entry) {
        const index = stackIndex(contextId)
        if (index < 0)
            return false

        const next = _stacks.slice(0)
        next[index] = entry
        _stacks = next
        stackChanged(contextId)
        return true
    }

    // The first stack becomes active. Registering an existing context replaces
    // its history, matching registerStack(contextId, QUndoStack*) ownership.
    function registerStack(contextId, options) {
        const key = String(contextId || "").trim()
        if (key.length === 0)
            return false

        const config = options || ({})
        const existingIndex = stackIndex(key)
        const nextEntry = {
            contextId: key,
            limit: normalizedLimit(config.limit),
            undo: [],
            redo: []
        }
        const next = _stacks.slice(0)
        if (existingIndex < 0)
            next.push(nextEntry)
        else
            next[existingIndex] = nextEntry
        _stacks = next

        if (_activeContextId.length === 0) {
            _activeContextId = key
            activeStackChanged(key)
        } else if (_activeContextId === key && existingIndex >= 0) {
            activeStackChanged(key)
        }
        stackChanged(key)
        return true
    }

    function removeStack(contextId) {
        const key = String(contextId || "")
        const index = stackIndex(key)
        if (index < 0)
            return false

        const next = _stacks.slice(0)
        next.splice(index, 1)
        _stacks = next
        stackRemoved(key)

        if (_activeContextId === key) {
            _activeContextId = next.length > 0 ? next[0].contextId : ""
            activeStackChanged(_activeContextId)
        }
        return true
    }

    function setActiveStack(contextId) {
        const key = String(contextId || "")
        if (key.length > 0 && stackIndex(key) < 0)
            return false
        if (_activeContextId === key)
            return true

        _activeContextId = key
        activeStackChanged(key)
        return true
    }

    // Records a snapshot command. By default the caller has already applied
    // `after`; applyOnFirstRedo asks the controller to apply it during this call.
    // prepareAfter may mutate its argument or return a replacement snapshot.
    function pushCommand(contextId, before, after, applySnapshot, options) {
        const key = String(contextId || "")
        const entry = stackEntry(key)
        if (!entry || typeof applySnapshot !== "function")
            return false

        const config = options || ({})
        const hasPreparer = typeof config.prepareAfter === "function"
        var command = {
            before: before,
            after: after,
            applySnapshot: applySnapshot,
            prepareAfter: function() {
                const prepared = config.prepareAfter(command.after)
                if (prepared !== undefined)
                    command.after = prepared
            },
            text: String(config.text || "")
        }
        const nextUndo = entry.undo.slice(0)
        nextUndo.push(command)
        while (nextUndo.length > entry.limit)
            nextUndo.shift()

        // QUndoStack calls redo() as the command is pushed. SnapshotUndoCommand
        // skips that first call unless a lazy builder or explicit apply is set.
        const shouldApply = hasPreparer || Boolean(config.applyOnFirstRedo)
        if (shouldApply) {
            if (hasPreparer) {
                try {
                    command.prepareAfter()
                } catch (error) {
                    operationFailed(key, "prepare", String(error))
                    return false
                }
            }
            if (!applyCommand(command, command.after, key, "push"))
                return false
        }

        publishEntry(key, {
            contextId: entry.contextId,
            limit: entry.limit,
            undo: nextUndo,
            redo: []
        })
        return true
    }

    function applyCommand(command, snapshot, contextId, operation) {
        try {
            command.applySnapshot(snapshot)
        } catch (error) {
            operationFailed(contextId, operation, String(error))
            return false
        }
        snapshotApplied(contextId, snapshot, operation)
        return true
    }

    function undo() {
        const key = _activeContextId
        const entry = stackEntry(key)
        if (!entry || entry.undo.length === 0)
            return false

        const command = entry.undo[entry.undo.length - 1]
        if (!applyCommand(command, command.before, key, "undo"))
            return false

        const nextUndo = entry.undo.slice(0, -1)
        const nextRedo = entry.redo.slice(0)
        nextRedo.push(command)
        publishEntry(key, {
            contextId: entry.contextId,
            limit: entry.limit,
            undo: nextUndo,
            redo: nextRedo
        })
        return true
    }

    function redo() {
        const key = _activeContextId
        const entry = stackEntry(key)
        if (!entry || entry.redo.length === 0)
            return false

        const command = entry.redo[entry.redo.length - 1]
        if (!applyCommand(command, command.after, key, "redo"))
            return false

        const nextRedo = entry.redo.slice(0, -1)
        const nextUndo = entry.undo.slice(0)
        nextUndo.push(command)
        while (nextUndo.length > entry.limit)
            nextUndo.shift()
        publishEntry(key, {
            contextId: entry.contextId,
            limit: entry.limit,
            undo: nextUndo,
            redo: nextRedo
        })
        return true
    }

    function clear(contextId) {
        const key = contextId === undefined ? _activeContextId : String(contextId)
        const entry = stackEntry(key)
        if (!entry)
            return false
        publishEntry(key, {
            contextId: entry.contextId,
            limit: entry.limit,
            undo: [],
            redo: []
        })
        return true
    }
}
