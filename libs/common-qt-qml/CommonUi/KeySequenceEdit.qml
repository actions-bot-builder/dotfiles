import QtQuick
import CommonUi
import Watchers.Native

// QKeySequenceEdit-like shortcut recorder. It stores PortableText-style
// sequences (for example "Ctrl+Shift+X, Ctrl+C") and commits after a pause.
Item {
    id: control

    property string keySequence: ""
    property int maximumSequenceLength: 4
    property int sequenceTimeoutMs: 1000
    property string placeholderText: qsTr("Press shortcut")
    property bool recording: false
    property bool readOnly: false
    property var pendingParts: []
    property string sequenceBeforeRecording: ""

    readonly property alias editorItem: sequenceField
    readonly property string displayText: recording && pendingParts.length > 0
            ? pendingParts.join(", ") : keySequence

    signal sequenceEdited(string sequence)
    signal editingFinished()
    signal recordingCanceled()

    implicitWidth: 200
    implicitHeight: sequenceField.implicitHeight

    function startRecording() {
        if (readOnly || recording)
            return false
        sequenceBeforeRecording = keySequence
        pendingParts = []
        recording = true
        sequenceField.forceActiveFocus()
        finishTimer.stop()
        return true
    }

    function finishRecording() {
        if (!recording)
            return false
        finishTimer.stop()
        recording = false
        pendingParts = []
        editingFinished()
        return true
    }

    function cancelRecording() {
        if (!recording)
            return false
        finishTimer.stop()
        keySequence = sequenceBeforeRecording
        pendingParts = []
        recording = false
        recordingCanceled()
        return true
    }

    function clear() {
        finishTimer.stop()
        keySequence = ""
        pendingParts = []
        if (recording)
            editingFinished()
        recording = false
        sequenceEdited(keySequence)
    }

    function isModifierKey(key) {
        return key === Qt.Key_Control || key === Qt.Key_Alt || key === Qt.Key_Shift
                || key === Qt.Key_Meta
    }

    function formatChord(event) {
        // NativeKeySequence uses QKeySequence, so key names, modifier order
        // and portable text stay identical to the C++ shortcut code.
        return NativeKeySequence.portableChord(event.key, event.modifiers, event.text)
    }

    function handleKey(event) {
        if (readOnly)
            return
        if (event.isAutoRepeat) {
            if (recording)
                event.accepted = true
            return
        }
        if (!recording && (event.key === Qt.Key_Escape || isModifierKey(event.key)))
            return
        if (!recording && !startRecording())
            return
        if (event.key === Qt.Key_Escape) {
            cancelRecording()
            event.accepted = true
            return
        }
        if (event.key === Qt.Key_Backspace && event.modifiers === Qt.NoModifier) {
            clear()
            event.accepted = true
            return
        }
        if (isModifierKey(event.key)) {
            event.accepted = true
            return
        }

        const chord = formatChord(event)
        event.accepted = true
        if (chord.length === 0)
            return

        const next = pendingParts.slice()
        if (next.length >= maximumSequenceLength)
            return
        next.push(chord)
        pendingParts = next
        keySequence = next.join(", ")
        sequenceEdited(keySequence)

        if (pendingParts.length >= maximumSequenceLength)
            finishRecording()
        else
            finishTimer.restart()
    }

    onSequenceTimeoutMsChanged: finishTimer.interval = Math.max(0, sequenceTimeoutMs)
    onMaximumSequenceLengthChanged: {
        if (maximumSequenceLength < 1)
            maximumSequenceLength = 1
    }

    TextField {
        id: sequenceField
        objectName: "keySequenceField"
        anchors.fill: parent
        text: control.displayText
        placeholderText: control.placeholderText
        readOnly: true
        focusPolicy: Qt.StrongFocus
        activeFocusOnTab: true
        Accessible.name: qsTr("Keyboard shortcut")
        Accessible.description: control.recording ? qsTr("Press a key combination")
                                                   : control.keySequence

        Keys.priority: Keys.BeforeItem
        Keys.onPressed: event => control.handleKey(event)
        onActiveFocusChanged: {
            if (activeFocus && !control.recording)
                control.startRecording()
            else if (!activeFocus && control.recording)
                control.finishRecording()
        }
    }

    Timer {
        id: finishTimer
        interval: Math.max(0, control.sequenceTimeoutMs)
        repeat: false
        onTriggered: control.finishRecording()
    }
}
