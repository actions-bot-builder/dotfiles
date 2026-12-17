import QtQuick

QtObject {
    id: control

    property int delay: 0
    property var reloadCallback: null
    readonly property bool pending: reloadTimer.running
    property var _pendingCallback: null

    signal reloaded()

    function setDelay(milliseconds) {
        delay = Math.max(0, Math.floor(Number(milliseconds) || 0))
    }

    function isPending() {
        return pending
    }

    // Coalesces a burst of triggers into one callback after the delay.
    // With no delay, the callback runs synchronously, like Debouncer::call().
    function trigger() {
        if (typeof reloadCallback !== "function")
            return

        _pendingCallback = reloadCallback
        if (delay === 0) {
            reloadTimer.stop()
            fire()
            return
        }
        reloadTimer.restart()
    }

    function cancel() {
        const wasPending = reloadTimer.running
        reloadTimer.stop()
        _pendingCallback = null
        return wasPending
    }

    function fire() {
        const callback = _pendingCallback
        _pendingCallback = null
        if (typeof callback === "function") {
            callback()
            reloaded()
        }
    }

    onDelayChanged: {
        if (delay < 0) {
            delay = 0
            return
        }
        if (delay === 0) {
            cancel()
        } else if (reloadTimer.running) {
            reloadTimer.restart()
        }
    }

    property Timer reloadTimer: Timer {
        interval: Math.max(0, control.delay)
        repeat: false
        onTriggered: control.fire()
    }
}
