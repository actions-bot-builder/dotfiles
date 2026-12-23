import QtQuick
import QtQuick.Controls as QQC
import QtTest

TestCase {
    id: testCase
    name: "ShortcutMap"
    property var buttonForTest: null

    Component {
        id: buttonComponent
        QQC.Button { checkable: true }
    }

    function createMap() {
        const component = Qt.createComponent(Qt.resolvedUrl("../CommonUi/ShortcutMap.qml"))
        verify(component.status === Component.Ready, component.errorString())
        const map = component.createObject(testCase)
        verify(map !== null, "ShortcutMap did not instantiate")
        return map
    }

    function test_dispatchAndReplacementKeepOnlyCurrentAction() {
        const map = createMap()
        let first = 0
        let second = 0

        verify(map.add("Ctrl+K", () => ++first, "First action"))
        verify(map.contains("Control+k"))
        verify(map.dispatch("CTRL+K"))
        compare(first, 1)

        verify(map.add("Control+k", () => ++second, "Second action"))
        compare(map.entries.length, 1)
        compare(map.entries[0].key, "Ctrl+K")
        compare(map.entries[0].description, "Second action")
        compare(map.helpText(), "Ctrl+K — Second action")
        verify(map.dispatch("Ctrl+K"))
        compare(first, 1)
        compare(second, 1)

        map.destroy()
    }

    function test_undocumentedActionsDispatchButStayOutOfHelp() {
        const map = createMap()
        let invoked = 0
        verify(map.add("Ctrl+K, Ctrl+C", () => ++invoked))
        verify(map.add("F5", () => ++invoked, "Refresh"))

        compare(map.entries.length, 1)
        compare(map.helpText(), "F5 — Refresh")
        verify(map.dispatch("CTRL+K, control+c"))
        compare(invoked, 1)

        verify(map.remove("ctrl+k, ctrl+c"))
        verify(!map.contains("Ctrl+K, Ctrl+C"))
        verify(!map.dispatch("Ctrl+K, Ctrl+C"))
        compare(map.helpText(), "F5 — Refresh")

        map.clear()
        compare(map.entries.length, 0)
        compare(map.helpText(), "")
        map.destroy()
    }

    function test_buttonRegistrationClicksCheckableTarget() {
        const map = createMap()
        const button = buttonComponent.createObject(testCase, { text: "Toggle" })
        verify(button !== null)
        buttonForTest = button

        verify(map.addButton("Ctrl+L", button, "Toggle option"))
        verify(map.dispatch("Ctrl+L"))
        verify(buttonForTest.checked)
        verify(map.dispatch("Ctrl+L"))
        verify(!buttonForTest.checked)

        button.destroy()
        buttonForTest = null
        map.destroy()
    }

    function test_invalidSequencesAndHandlersAreRejected() {
        const map = createMap()
        verify(!map.add("", () => {}))
        verify(!map.add("Ctrl+K", null))
        verify(!map.add("Ctrl+K+J", () => {}))
        verify(!map.contains("Ctrl+K"))
        map.destroy()
    }
}
