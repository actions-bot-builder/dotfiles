pragma ComponentBehavior: Bound

import QtQml

// Host-routed Escape handling. Call handleEscape() from the host's Keys
// handler; this object owns only the double-press timing and callbacks.
QtObject {
    id: control

    property int doubleEscapeTimeoutMs: 600
    property var singleEscapeCallback: null
    property var doubleEscapeCallback: null
    readonly property bool waitingForSecondEscape: timeout.running

    signal singleEscapeEvaluated(bool dismissed)
    signal doubleEscapeTriggered()

    property Timer timeout: Timer {
        interval: Math.max(0, Math.trunc(Number(control.doubleEscapeTimeoutMs) || 0))
        repeat: false
        onTriggered: control.pendingDoubleEscape = false
    }

    property bool pendingDoubleEscape: false

    function reset() {
        timeout.stop()
        pendingDoubleEscape = false
    }

    // Returns true to tell the host that this Escape was consumed.
    function handleEscape() {
        if (pendingDoubleEscape) {
            reset()
            if (typeof doubleEscapeCallback === "function")
                doubleEscapeCallback()
            doubleEscapeTriggered()
            return true
        }

        pendingDoubleEscape = true
        timeout.restart()
        const dismissed = typeof singleEscapeCallback === "function"
            ? Boolean(singleEscapeCallback()) : false
        singleEscapeEvaluated(dismissed)
        if (dismissed)
            reset()
        return true
    }
}
