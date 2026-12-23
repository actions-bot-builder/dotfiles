import QtQuick

// Temporarily shows caller-triggered feedback, then restores the button's
// idle label and variant. A non-positive timeout keeps the feedback until
// reset() is called.
Button {
    id: control

    property string feedbackText: qsTr("Done")
    property int resetTimeoutMs: 1500
    property string feedbackVariant: ""
    property bool showingFeedback: false

    property string idleText: ""
    property string idleVariant: "default"
    property bool updatingDisplay: false

    function showFeedback(text, timeoutMs) {
        if (!showingFeedback) {
            idleText = control.text
            idleVariant = control.variant
        }

        updatingDisplay = true
        control.text = text && text.length > 0 ? text : feedbackText
        if (feedbackVariant.length > 0)
            control.variant = feedbackVariant
        updatingDisplay = false
        showingFeedback = true

        const delay = timeoutMs === undefined || timeoutMs < 0
                ? resetTimeoutMs : timeoutMs
        revertTimer.stop()
        if (delay > 0) {
            revertTimer.interval = delay
            revertTimer.start()
        }
    }

    function reset() {
        revertTimer.stop()
        if (!showingFeedback)
            return
        updatingDisplay = true
        control.text = idleText
        control.variant = idleVariant
        updatingDisplay = false
        showingFeedback = false
    }

    onTextChanged: {
        if (!updatingDisplay && !showingFeedback)
            idleText = text
    }
    onVariantChanged: {
        if (!updatingDisplay && !showingFeedback)
            idleVariant = variant
    }

    Timer {
        id: revertTimer
        repeat: false
        onTriggered: control.reset()
    }
}
