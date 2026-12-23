pragma ComponentBehavior: Bound

import QtQml

// Delayed hover gesture driven by host-routed pointer events. watch() enables
// enter/move/leave handling; delegates may call start()/cancel() directly.
QtObject {
    id: control

    property int delayMs: 500
    property point globalPosition: Qt.point(0, 0)
    property int _activeDelayMs: 500
    property bool watching: false
    property bool pending: false
    property var callback: null
    property var cancelHandler: null

    signal triggered(point globalPosition)
    signal cancelled()

    property Timer timer: Timer {
        interval: control._activeDelayMs
        repeat: false
        onTriggered: {
            control.pending = false
            if (typeof control.callback === "function")
                control.callback(control.globalPosition)
            control.triggered(control.globalPosition)
        }
    }

    function setDelayMs(value) {
        delayMs = Math.max(0, Math.trunc(Number(value) || 0))
    }

    function watch() {
        watching = true
    }

    function unwatch() {
        watching = false
        cancel()
    }

    function start(position) {
        if (!position || typeof position.x !== "number" || typeof position.y !== "number")
            return false
        if (pending)
            notifyCancelled()
        globalPosition = Qt.point(position.x, position.y)
        _activeDelayMs = Math.max(0, Math.trunc(Number(delayMs) || 0))
        pending = true
        timer.restart()
        return true
    }

    function notifyCancelled() {
        if (typeof cancelHandler === "function")
            cancelHandler()
        cancelled()
    }

    function cancel() {
        timer.stop()
        pending = false
        notifyCancelled()
    }

    function isPending() {
        return pending
    }

    function handleEnter(position) {
        return watching ? start(position) : false
    }

    // A move while the delay is pending restarts the gesture with the latest
    // position, and notifies the cancel handler before the timer is extended.
    function handleMouseMove(position) {
        if (!watching || !pending)
            return false
        if (!position || typeof position.x !== "number" || typeof position.y !== "number")
            return false
        return start(position)
    }

    function handleLeave() {
        if (!watching)
            return false
        cancel()
        return true
    }
}
