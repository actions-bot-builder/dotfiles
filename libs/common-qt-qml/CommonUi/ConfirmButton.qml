import QtQuick

// Two-step destructive action. The first click arms the button; a second
// click emits confirmed. Set timeoutMs <= 0 to require an explicit second
// click without an automatic reset.
Button {
    id: control

    compact: true

    property string promptText: qsTr("Are you sure?")
    property int timeoutMs: 3000
    property string confirmVariant: "danger"
    property var context: undefined
    property bool confirming: false

    property string idleText: ""
    property string idleVariant: "default"
    property bool updatingDisplay: false

    signal confirmed()
    signal confirmedWithContext(var context)

    function reset() {
        timer.stop()
        if (!confirming)
            return
        updatingDisplay = true
        control.text = idleText
        control.variant = idleVariant
        updatingDisplay = false
        confirming = false
    }

    function handleClick() {
        if (confirming) {
            const confirmedContext = context
            reset()
            confirmed()
            confirmedWithContext(confirmedContext)
            return
        }

        idleText = control.text
        idleVariant = control.variant
        updatingDisplay = true
        control.text = promptText
        if (confirmVariant.length > 0)
            control.variant = confirmVariant
        updatingDisplay = false
        confirming = true
        timer.stop()
        if (timeoutMs > 0) {
            timer.interval = timeoutMs
            timer.start()
        }
    }

    Connections {
        target: control
        function onClicked() { control.handleClick() }
    }

    onTextChanged: {
        if (!updatingDisplay && !confirming)
            idleText = text
    }
    onVariantChanged: {
        if (!updatingDisplay && !confirming)
            idleVariant = variant
    }

    Timer {
        id: timer
        repeat: false
        onTriggered: control.reset()
    }
}
