import QtQuick
import CommonUi

// Reusable status state for a text item. Bind its `text` and `color` to
// statusText and statusColor; each instance owns its own timeout.
QtObject {
    id: control

    enum Severity {
        Neutral,
        Success,
        Warning,
        Error
    }

    readonly property int severityNeutral: 0
    readonly property int severitySuccess: 1
    readonly property int severityWarning: 2
    readonly property int severityError: 3

    property string defaultText: ""
    property bool _componentReady: false
    property bool _messageActive: false
    property string _messageText: ""
    property int _messageSeverity: control.severityNeutral
    property double _messageSequence: 0
    property double _timerSequence: -1
    property Timer _revertTimer: Timer {
        repeat: false
        onTriggered: {
            if (control._timerSequence === control._messageSequence && control._messageActive)
                control.revert()
        }
    }

    readonly property string statusText: _messageActive ? _messageText : defaultText
    readonly property color statusColor: {
        switch (currentSeverity) {
        case control.severitySuccess:
            return Theme.successHover
        case control.severityWarning:
            return Theme.warningHover
        case control.severityError:
            return Theme.dangerHover
        case control.severityNeutral:
        default:
            return Theme.muted
        }
    }
    readonly property int currentSeverity: _messageActive ? _messageSeverity : control.severityNeutral
    readonly property bool messageActive: _messageActive
    readonly property bool timerActive: _revertTimer.running

    signal messageShown(int severity)
    signal reverted()

    function setDefaultText(text) {
        const nextText = text === undefined || text === null ? "" : String(text)
        if (defaultText === nextText) {
            if (!_messageActive)
                revert()
            return
        }
        defaultText = nextText
    }

    function showSuccess(text, timeoutMs) {
        showMessage(text, control.severitySuccess, timeoutMs === undefined ? 3000 : timeoutMs)
    }

    function showError(text, timeoutMs) {
        showMessage(text, control.severityError, timeoutMs === undefined ? 5000 : timeoutMs)
    }

    function showWarning(text, timeoutMs) {
        showMessage(text, control.severityWarning, timeoutMs === undefined ? 4000 : timeoutMs)
    }

    function showNeutral(text, timeoutMs) {
        showMessage(text, control.severityNeutral, timeoutMs === undefined ? 0 : timeoutMs)
    }

    function showMessage(text, severity, timeoutMs) {
        const nextSequence = _messageSequence + 1
        _messageSequence = nextSequence
        _revertTimer.stop()
        _timerSequence = -1
        _messageText = text === undefined || text === null ? "" : String(text)
        _messageSeverity = severity
        _messageActive = true

        // A messageShown handler can synchronously display a newer message.
        // Do not let this call start a timer that would dismiss that message.
        messageShown(severity)
        if (_messageSequence !== nextSequence)
            return

        const duration = Math.trunc(Number(timeoutMs))
        if (duration > 0) {
            _timerSequence = nextSequence
            _revertTimer.interval = duration
            _revertTimer.start()
        }
    }

    function revert() {
        _messageSequence += 1
        _timerSequence = -1
        _revertTimer.stop()
        _messageActive = false
        _messageText = ""
        _messageSeverity = control.severityNeutral
        reverted()
    }

    onDefaultTextChanged: {
        // Declarative initial values do not produce a synthetic reverted event.
        // Later idle updates do, matching setDefaultText() on the controller.
        if (_componentReady && !_messageActive)
            revert()
    }

    Component.onCompleted: _componentReady = true

}
