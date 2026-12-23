pragma ComponentBehavior: Bound

import QtQuick
import QtTest

TestCase {
    id: testCase
    name: "CommonUiTimeEdit"

    function at(hour, minute, second, millisecond) {
        return new Date(2000, 0, 1, hour, minute, second || 0, millisecond || 0)
    }

    function createTimeEdit(properties) {
        const component = Qt.createComponent(Qt.resolvedUrl("../CommonUi/TimeEdit.qml"))
        if (component.status === Component.Loading)
            tryVerify(() => component.status !== Component.Loading, 3000)
        verify(component.status === Component.Ready, component.errorString())
        const edit = component.createObject(testCase, properties || ({}))
        verify(edit !== null, component.errorString())
        return edit
    }

    function test_defaultAndCustomFormatsEditTime() {
        const edit = createTimeEdit({ time: at(9, 7, 5) })
        compare(edit.displayText, "09:07:05")
        compare(edit.editor.text, "09:07:05")

        edit.displayFormat = "hh:mm AP"
        compare(edit.displayText, Qt.formatTime(at(9, 7, 5), "hh:mm AP"))
        verify(edit.commitInput("01:20 PM"))
        compare(edit.time.getHours(), 13)
        compare(edit.time.getMinutes(), 20)
        compare(edit.time.getSeconds(), 5)
        compare(edit.editText, edit.displayText)

        verify(!edit.commitInput("25:70 PM"))
        compare(edit.time.getHours(), 13)
        compare(edit.editText, edit.displayText)
        edit.destroy()
    }

    function test_sectionStepsRespectBoundsAndStepSize() {
        const edit = createTimeEdit({
            time: at(9, 0, 0),
            minimumTime: at(8, 0, 0),
            maximumTime: at(10, 0, 0),
            stepSize: 1
        })

        verify(edit.stepBy(1))
        compare(edit.time.getHours(), 10)
        verify(!edit.stepBy(1))
        compare(edit.time.getHours(), 10)

        edit.currentSectionIndex = 1
        edit.stepSize = 5
        verify(edit.stepBy(-1))
        compare(edit.time.getHours(), 9)
        compare(edit.time.getMinutes(), 55)

        edit.time = at(8, 0, 0)
        edit.currentSectionIndex = 0
        verify(!edit.stepBy(-1))
        compare(edit.time.getHours(), 8)
        edit.destroy()
    }

    function test_keyboardNavigationSteppingCommitAndEscape() {
        const edit = createTimeEdit({ time: at(12, 34, 56) })
        edit.editor.cursorPosition = 3
        compare(edit.currentSectionIndex, 1)

        const up = { key: Qt.Key_Up, modifiers: Qt.NoModifier, text: "", accepted: false }
        verify(edit.handleKey(up))
        verify(up.accepted)
        compare(edit.time.getHours(), 12)
        compare(edit.time.getMinutes(), 35)
        compare(edit.time.getSeconds(), 56)

        const right = { key: Qt.Key_Right, modifiers: Qt.NoModifier, text: "", accepted: false }
        verify(edit.handleKey(right))
        verify(right.accepted)
        compare(edit.currentSectionIndex, 2)

        const down = { key: Qt.Key_Down, modifiers: Qt.NoModifier, text: "", accepted: false }
        verify(edit.handleKey(down))
        compare(edit.time.getSeconds(), 55)

        edit.editText = "14:20:30"
        edit.inputDirty = true
        const enter = { key: Qt.Key_Return, modifiers: Qt.NoModifier, text: "\n", accepted: false }
        verify(edit.handleKey(enter))
        verify(enter.accepted)
        compare(edit.time.getHours(), 14)
        compare(edit.time.getMinutes(), 20)
        compare(edit.time.getSeconds(), 30)

        edit.editText = "invalid"
        edit.inputDirty = true
        const escape = { key: Qt.Key_Escape, modifiers: Qt.NoModifier, text: "", accepted: false }
        verify(edit.handleKey(escape))
        verify(escape.accepted)
        compare(edit.time.getHours(), 14)
        compare(edit.editText, "14:20:30")
        edit.destroy()
    }
}
