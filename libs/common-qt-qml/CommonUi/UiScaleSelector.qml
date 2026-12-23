import QtQuick
import CommonUi

// Numeric UI-scale selector matching CommonUi::UiScaleSelector. The original
// widget only emits the selected percentage; app-level persistence and the
// next-launch scale policy stay with its owner. QML hosts may read/write their
// app scale through the optional callbacks below.
Item {
    id: control

    // QSpinBox starts at zero; applying the C++ widget's 75..300 range clamps
    // that initial value to the lower bound.
    property int percent: 75
    property int minimumPercent: 75
    property int maximumPercent: 300
    property bool accelerated: true
    property int accelerationDelayMs: 400
    property int accelerationIntervalMs: 100
    property int minimumRepeatIntervalMs: 40
    property int accelerationAfterMs: 1000
    property var currentPercentProvider: null // () -> current integer percentage
    property var setPercentCallback: null // (percent) -> void

    readonly property real scaleFactor: percent / 100.0
    readonly property alias spinBox: percentSpinBox

    property bool _ready: false
    property bool _syncingCurrent: false
    property bool _normalizing: false
    property int _repeatDirection: 0
    property int _repeatElapsedMs: 0

    signal percentSelected(int percent)

    implicitWidth: percentSpinBox.implicitWidth
    implicitHeight: percentSpinBox.implicitHeight

    function clampPercent(value) {
        const low = Math.min(minimumPercent, maximumPercent)
        const high = Math.max(minimumPercent, maximumPercent)
        const numeric = Number(value)
        if (!isFinite(numeric))
            return Math.max(low, Math.min(high, 100))
        return Math.max(low, Math.min(high, Math.round(numeric)))
    }

    function setPercent(value) {
        const bounded = clampPercent(value)
        if (percent !== bounded)
            percent = bounded
        return percent
    }

    function refreshCurrentPercent() {
        if (typeof currentPercentProvider !== "function")
            return false
        try {
            _syncingCurrent = true
            setPercent(currentPercentProvider())
            _syncingCurrent = false
            syncSpinBox()
            return true
        } catch (error) {
            _syncingCurrent = false
            console.warn("UiScaleSelector current percent provider failed:", error)
            return false
        }
    }

    function syncSpinBox() {
        if (percentSpinBox && percentSpinBox.value !== percent)
            percentSpinBox.value = percent
    }

    function beginStepRepeat(direction) {
        stopStepRepeat()
        if (!accelerated || (direction > 0 && !percentSpinBox.canStepUp)
                || (direction < 0 && !percentSpinBox.canStepDown))
            return false
        _repeatDirection = direction > 0 ? 1 : -1
        _repeatElapsedMs = 0
        percentSpinBox.stepBy(_repeatDirection)
        repeatTimer.interval = Math.max(1, accelerationDelayMs)
        repeatTimer.start()
        return true
    }

    function stopStepRepeat() {
        repeatTimer.stop()
        _repeatDirection = 0
        _repeatElapsedMs = 0
    }

    function notifyPercentSelected() {
        percentSelected(percent)
        if (typeof setPercentCallback === "function") {
            try {
                setPercentCallback(percent)
            } catch (error) {
                console.warn("UiScaleSelector set percent callback failed:", error)
            }
        }
    }

    Component.onCompleted: {
        refreshCurrentPercent()
        syncSpinBox()
        _ready = true
    }

    onPercentChanged: {
        const bounded = clampPercent(percent)
        if (bounded !== percent) {
            _normalizing = true
            percent = bounded
            _normalizing = false
            syncSpinBox()
            if (_ready && !_syncingCurrent)
                notifyPercentSelected()
            return
        }

        syncSpinBox()
        if (!_ready || _syncingCurrent || _normalizing)
            return

        notifyPercentSelected()
    }

    onMinimumPercentChanged: setPercent(percent)
    onMaximumPercentChanged: setPercent(percent)

    SpinBox {
        id: percentSpinBox
        objectName: "uiScalePercentSpinBox"
        anchors.fill: parent
        from: Math.min(control.minimumPercent, control.maximumPercent)
        to: Math.max(control.minimumPercent, control.maximumPercent)
        stepSize: 1
        decimals: 0
        suffix: "%"
        keyboardTracking: true
        Accessible.name: qsTr("UI scale percentage")
        Accessible.description: qsTr("Changes apply after restarting the application")

        onValueModified: control.setPercent(value)
    }

    // QSpinBox::setAccelerated(true) repeats while a step arrow stays pressed.
    // These transparent hit areas replace the base QML SpinBox's click-only
    // arrow hit test, preserving one-step clicks and speeding up sustained holds.
    MouseArea {
        objectName: "uiScaleStepUp"
        x: parent.width - Tokens.inputSpinboxArrowWidth
        y: 0
        width: Tokens.inputSpinboxArrowWidth
        height: parent.height / 2
        z: 2
        enabled: control.accelerated && percentSpinBox.canStepUp
        cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
        onPressed: control.beginStepRepeat(1)
        onReleased: control.stopStepRepeat()
        onCanceled: control.stopStepRepeat()
    }

    MouseArea {
        objectName: "uiScaleStepDown"
        x: parent.width - Tokens.inputSpinboxArrowWidth
        y: parent.height / 2
        width: Tokens.inputSpinboxArrowWidth
        height: parent.height - y
        z: 2
        enabled: control.accelerated && percentSpinBox.canStepDown
        cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
        onPressed: control.beginStepRepeat(-1)
        onReleased: control.stopStepRepeat()
        onCanceled: control.stopStepRepeat()
    }

    Timer {
        id: repeatTimer
        repeat: true
        interval: Math.max(1, control.accelerationDelayMs)
        onTriggered: {
            if (control._repeatDirection === 0) {
                stop()
                return
            }
            percentSpinBox.stepBy(control._repeatDirection)
            control._repeatElapsedMs += interval
            interval = control._repeatElapsedMs >= control.accelerationAfterMs
                    ? Math.max(1, control.minimumRepeatIntervalMs)
                    : Math.max(1, control.accelerationIntervalMs)
            if ((control._repeatDirection > 0 && !percentSpinBox.canStepUp)
                    || (control._repeatDirection < 0 && !percentSpinBox.canStepDown))
                control.stopStepRepeat()
        }
    }
}
