import QtQuick
import QtQuick.Window
import QtTest

TestCase {
    id: testCase
    name: "CommonUiExtendedStandardControls"
    when: windowShown

    Window {
        id: hostWindow
        visible: true
        width: 640
        height: 420

        Item {
            id: hostContent
            anchors.fill: parent
        }
    }

    function createControl(fileName, properties) {
        const component = Qt.createComponent(Qt.resolvedUrl("../CommonUi/" + fileName + ".qml"))
        if (component.status === Component.Loading)
            tryVerify(() => component.status !== Component.Loading, 3000)
        verify(component.status === Component.Ready, component.errorString())
        const options = Object.assign({ width: 360 }, properties || ({}))
        const control = component.createObject(hostContent, options)
        verify(control !== null, component.errorString())
        wait(20)
        return control
    }

    function test_lcdNumberFormatsClipsAndSignalsOverflow() {
        const lcd = createControl("LcdNumber", { numDigits: 3, value: 65 })
        compare(lcd.displayText, "65")
        verify(!lcd.hasOverflow)

        let overflowCount = 0
        lcd.overflow.connect(() => overflowCount += 1)
        lcd.display(1234)
        compare(lcd.valueText, "1234")
        compare(lcd.displayText, "234")
        verify(lcd.hasOverflow)
        verify(overflowCount > 0)

        lcd.displayMode = "hex"
        lcd.display(255)
        compare(lcd.displayText, "FF")
        lcd.displayMode = "dec"
        lcd.display(75.5)
        // With the default large decimal point, the dot occupies one of the
        // display cells just as it does in QLCDNumber.
        compare(lcd.displayText, "5.5")
        verify(lcd.hasOverflow)
        lcd.numDigits = 4
        compare(lcd.displayText, "75.5")
        verify(!lcd.hasOverflow)
        lcd.numDigits = 3
        lcd.smallDecimalPoint = true
        compare(lcd.displayText, "75.5")
        verify(!lcd.hasOverflow)
        lcd.clear()
        compare(lcd.displayText, "")
        verify(!lcd.hasOverflow)
        lcd.destroy()
    }

    function test_commandLinkButtonActivatesAndExposesDescription() {
        const button = createControl("CommandLinkButton", {
            text: "Command Link Button",
            description: "Action description text below title"
        })
        compare(button.accessibleText, "Command Link Button. Action description text below title")
        compare(button.description, "Action description text below title")

        let clickedCount = 0
        button.clicked.connect(() => clickedCount += 1)
        hostWindow.requestActivate()
        tryVerify(() => hostWindow.active)
        mouseClick(button, button.width / 2, button.height / 2)
        compare(clickedCount, 1)
        button.destroy()
    }

    function test_keySequenceEditCapturesMultipleChordsAndFinishesAfterPause() {
        const editor = createControl("KeySequenceEdit", {
            width: 360,
            sequenceTimeoutMs: 180,
            keySequence: "Ctrl+Shift+X"
        })
        let edited = ""
        let finishedCount = 0
        editor.sequenceEdited.connect(value => edited = value)
        editor.editingFinished.connect(() => finishedCount += 1)

        hostWindow.requestActivate()
        tryVerify(() => hostWindow.active)
        mouseClick(editor.editorItem, editor.editorItem.width / 2, editor.editorItem.height / 2)
        tryCompare(editor, "recording", true)
        keyClick(Qt.Key_K, Qt.ControlModifier)
        compare(editor.keySequence, "Ctrl+K")
        keyClick(Qt.Key_C, Qt.ControlModifier)
        compare(editor.keySequence, "Ctrl+K, Ctrl+C")
        compare(edited, "Ctrl+K, Ctrl+C")
        tryCompare(editor, "recording", false, 1500)
        compare(finishedCount, 1)

        // The editor remains focused after committing; the next key must start
        // a fresh sequence instead of being ignored until focus changes.
        keyClick(Qt.Key_R, Qt.ControlModifier)
        compare(editor.keySequence, "Ctrl+R")
        tryCompare(editor, "recording", false, 1500)
        compare(finishedCount, 2)
        editor.destroy()
    }

    function test_keySequenceEditEscapeRestoresAndBackspaceClears() {
        const editor = createControl("KeySequenceEdit", {
            width: 360,
            sequenceTimeoutMs: 1000,
            keySequence: "Ctrl+Shift+X"
        })
        let cancelCount = 0
        editor.recordingCanceled.connect(() => cancelCount += 1)

        hostWindow.requestActivate()
        tryVerify(() => hostWindow.active)
        editor.startRecording()
        editor.editorItem.forceActiveFocus()
        keyClick(Qt.Key_Q, Qt.ControlModifier)
        compare(editor.keySequence, "Ctrl+Q")
        keyClick(Qt.Key_Escape)
        compare(editor.keySequence, "Ctrl+Shift+X")
        verify(!editor.recording)
        compare(cancelCount, 1)

        editor.startRecording()
        editor.editorItem.forceActiveFocus()
        keyClick(Qt.Key_Backspace)
        compare(editor.keySequence, "")
        verify(!editor.recording)
        editor.destroy()
    }
}
