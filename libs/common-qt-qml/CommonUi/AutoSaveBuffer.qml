import QtQuick

// QML port of CommonUi::AutoSaveBuffer<T>. Keys identify the record that a
// staged value belongs to, so changing the current selection cannot redirect
// a pending write to a different record.
QtObject {
    id: control

    property int debounceInterval: 500
    property var commitHandler: null
    property Timer debounceTimer: Timer {
        interval: Math.max(0, control.debounceInterval)
        repeat: false
        onTriggered: control.flushNow()
    }
    property var _keys: []
    property var _values: new Map()

    readonly property bool hasPendingWrites: _keys.length > 0

    signal commitFailed(string key, string reason)
    signal valueCommitted(string key, var value)

    function stage(key, value) {
        const stableKey = String(key || "")
        if (stableKey.length === 0)
            return false

        const values = new Map(_values)
        const keys = _keys.slice()
        if (keys.indexOf(stableKey) === -1)
            keys.push(stableKey)
        values.set(stableKey, value)
        _values = values
        _keys = keys

        if (debounceInterval > 0)
            debounceTimer.restart()
        else
            flushNow()
        return true
    }

    function isDirty(key) {
        return _keys.indexOf(String(key || "")) !== -1
    }

    function dirtyKeys() {
        return _keys.slice()
    }

    function setDebounceInterval(milliseconds) {
        debounceInterval = Math.max(0, Math.floor(Number(milliseconds) || 0))
        if (debounceInterval === 0 && hasPendingWrites)
            flushNow()
    }

    function flushNow() {
        debounceTimer.stop()
        if (typeof commitHandler !== "function" || _keys.length === 0)
            return false

        const pending = _keys.map(key => ({ key: key, value: _values.get(key) }))
        _values = new Map()
        _keys = []

        let allCommitted = true
        for (const entry of pending) {
            const key = entry.key
            const value = entry.value
            let failed = false
            try {
                const result = commitHandler(key, value)
                failed = result === false
            } catch (error) {
                failed = true
                commitFailed(key, String(error))
            }
            if (failed) {
                allCommitted = false
                // Preserve a value staged reentrantly by the callback in
                // preference to restoring the value whose write just failed.
                if (!isDirty(key)) {
                    _keys.push(key)
                    _values.set(key, value)
                }
            } else {
                valueCommitted(key, value)
            }
        }
        return allCommitted
    }

    function discard(key) {
        const stableKey = String(key || "")
        if (!isDirty(stableKey))
            return
        const values = new Map(_values)
        values.delete(stableKey)
        _values = values
        _keys = _keys.filter(entry => entry !== stableKey)
        if (!hasPendingWrites)
            debounceTimer.stop()
    }

    function discardAll() {
        debounceTimer.stop()
        _values = new Map()
        _keys = []
    }
}
