import QtQuick

QtObject {
    id: control

    property int interval: 0
    readonly property bool pending: debounceTimer.running
    property var _pendingCallback: null

    signal triggered()

    function setInterval(milliseconds) {
        interval = Math.max(0, Math.floor(Number(milliseconds) || 0))
    }

    function isPending() {
        return pending
    }

    // Replaces the pending callback and restarts the single-shot timer.
    // A zero interval follows CommonQt::Debouncer and calls immediately.
    function call(callback) {
        _pendingCallback = callback
        if (interval === 0) {
            debounceTimer.stop()
            fire()
            return
        }
        debounceTimer.restart()
    }

    function cancel() {
        const wasPending = debounceTimer.running
        debounceTimer.stop()
        _pendingCallback = null
        return wasPending
    }

    function fire() {
        const callback = _pendingCallback
        _pendingCallback = null
        if (typeof callback === "function")
            callback()
        triggered()
    }

    onIntervalChanged: {
        if (interval < 0) {
            interval = 0
            return
        }
        if (interval === 0)
            cancel()
    }

    property Timer debounceTimer: Timer {
        interval: Math.max(0, control.interval)
        repeat: false
        onTriggered: control.fire()
    }
}
