pragma ComponentBehavior: Bound

import QtQuick
import QtQml

// Coordinates asynchronous delete/restore callbacks for rows that can be
// removed optimistically. The host owns the data model; this object owns the
// per-id mutation state and optional undo toast.
QtObject {
    id: control

    property var deleteMutation: null
    property var restoreMutation: null
    property var titleProvider: null
    property Item toastParent: null
    property string confirmText: qsTr("Confirm deletion")
    property int confirmTimeoutMs: 4000
    property bool requireDoubleClick: true
    property int undoTimeoutMs: Tokens.motionDurationToastDefault
    property var _pending: []
    property var _boundButtons: []
    property bool _disposed: false

    readonly property var pendingIds: _pending.map(function(entry) { return entry.id })

    signal restoreRequested(string id)
    signal deleteFinished(string id, string status)
    signal restoreFinished(string id, string status)
    signal mutationFailed(string id, string operation, string message)

    function entryFor(id) {
        const key = String(id || "")
        return _pending.find(function(entry) { return entry.id === key }) || null
    }

    function isPending(id) {
        return entryFor(id) !== null
    }

    function isDeleteInFlight(id) {
        const entry = entryFor(id)
        return entry !== null && !entry.deleteFinished
    }

    function setEntry(updated) {
        const next = _pending.slice(0)
        const index = next.findIndex(function(entry) { return entry.id === updated.id })
        if (index < 0)
            next.push(updated)
        else
            next[index] = updated
        _pending = next
    }

    function removeEntry(id) {
        const key = String(id || "")
        const next = _pending.filter(function(entry) { return entry.id !== key })
        if (next.length === _pending.length)
            return false
        _pending = next
        return true
    }

    function titleFor(id) {
        if (typeof titleProvider !== "function")
            return id
        try {
            const title = titleProvider(id)
            return title === undefined || title === null || String(title).length === 0
                    ? id : String(title)
        } catch (error) {
            mutationFailed(id, "title", String(error))
            return id
        }
    }

    function showUndoToast(id, title) {
        if (!toastParent)
            return null
        const toast = ToastStack.postUndo(toastParent,
                                         qsTr("Removed %1").arg(title),
                                         "",
                                         function() { control.requestRestore(id) },
                                         undoTimeoutMs)
        return toast
    }

    function requestDelete(id) {
        const key = String(id || "")
        if (key.length === 0 || isPending(key) || typeof deleteMutation !== "function")
            return false

        const entry = {
            id: key,
            title: titleFor(key),
            deleteFinished: false,
            restoreRequested: false,
            restoreInFlight: false,
            toast: null
        }
        entry.toast = showUndoToast(key, entry.title)
        setEntry(entry)

        let completed = false
        try {
            deleteMutation(key, function(status) {
                if (completed)
                    return
                completed = true
                control.finishDelete(key, status)
            })
        } catch (error) {
            mutationFailed(key, "delete", String(error))
            finishDelete(key, "Rejected")
        }
        return true
    }

    function finishDelete(id, status) {
        const entry = entryFor(id)
        if (_disposed || !entry || entry.deleteFinished)
            return false
        entry.deleteFinished = true
        setEntry(entry)
        deleteFinished(entry.id, String(status || "Rejected"))
        if (entry.restoreRequested)
            runRestore(entry.id)
        return true
    }

    function requestRestore(id) {
        const key = String(id || "")
        if (key.length === 0)
            return false
        restoreRequested(key)

        const entry = entryFor(key)
        if (!entry) {
            runRestore(key)
            return true
        }
        if (!entry.deleteFinished) {
            entry.restoreRequested = true
            setEntry(entry)
            return true
        }
        if (entry.restoreInFlight)
            return false
        runRestore(key)
        return true
    }

    function runRestore(id) {
        const key = String(id || "")
        const entry = entryFor(key)
        if (entry && entry.restoreInFlight)
            return false
        if (entry) {
            entry.restoreInFlight = true
            setEntry(entry)
        }
        if (typeof restoreMutation !== "function") {
            dropPending(key)
            return false
        }

        let completed = false
        try {
            restoreMutation(key, function(status) {
                if (completed)
                    return
                completed = true
                if (_disposed)
                    return
                dropPending(key)
                restoreFinished(key, String(status || "Rejected"))
            })
        } catch (error) {
            mutationFailed(key, "restore", String(error))
            if (entry)
                dropPending(key)
            restoreFinished(key, "Rejected")
        }
        return true
    }

    function dismissToast(entry) {
        if (entry && entry.toast) {
            entry.toast.dismiss()
            entry.toast = null
        }
    }

    function dropPending(id) {
        const entry = entryFor(id)
        if (!entry)
            return false
        dismissToast(entry)
        return removeEntry(entry.id)
    }

    function forget(id) {
        return dropPending(id)
    }

    // Mirrors DeletableItemController::bindConfirmButton. Rebinding a button
    // changes its context without adding another signal connection.
    function bindConfirmButton(button, id) {
        if (!button || typeof button.confirmedWithContext === "undefined")
            return false
        button.promptText = confirmText
        button.timeoutMs = confirmTimeoutMs
        button.context = String(id || "")
        if (_boundButtons.indexOf(button) < 0) {
            const next = _boundButtons.slice(0)
            next.push(button)
            _boundButtons = next
            button.clicked.connect(function() {
                if (!control.requireDoubleClick) {
                    control.requestDelete(String(button.context || ""))
                    Qt.callLater(function() { button.reset() })
                }
            })
            button.confirmedWithContext.connect(function(context) {
                if (control.requireDoubleClick)
                    control.requestDelete(String(context || ""))
            })
        }
        return true
    }

    function dispose() {
        _disposed = true
        const entries = _pending.slice(0)
        for (let i = 0; i < entries.length; ++i)
            dismissToast(entries[i])
        _pending = []
    }

    Component.onDestruction: dispose()
}
