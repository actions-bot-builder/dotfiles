import QtQuick
import QtQuick.Window
import QtTest

TestCase {
    id: testCase
    name: "CommonUiComboBoxDelegate"
    when: windowShown

    Component {
        id: hostComponent

        Window {
            width: 320
            height: 120
            visible: true
        }
    }

    property var host
    property var editor

    function init() {
        host = hostComponent.createObject(testCase)
        verify(host !== null)
        tryVerify(() => host.active)
        const component = Qt.createComponent(Qt.resolvedUrl("../CommonUi/ComboBoxDelegate.qml"))
        if (component.status === Component.Loading)
            tryVerify(() => component.status !== Component.Loading, 3000)
        verify(component.status === Component.Ready, component.errorString())
        editor = component.createObject(host.contentItem, {
            width: 180,
            options: ["Alpha", "Beta", "Gamma"]
        })
        verify(editor !== null, component.errorString())
    }

    function cleanup() {
        if (editor)
            editor.destroy()
        editor = null
        if (host)
            host.destroy()
        host = null
    }

    function test_activationCommitsSelectionAndExitsEditingWithoutEnter() {
        const commits = []
        editor.commitRequested.connect(value => commits.push(value))
        editor.beginEdit("Alpha")
        compare(editor.currentIndex, 0)
        verify(editor.editing)

        editor.popup.open()
        tryVerify(() => editor.popupOpen)
        const list = editor.popup.contentItem
        list.positionViewAtIndex(1, ListView.Beginning)
        tryVerify(() => list.itemAtIndex(1) !== null)
        const option = list.itemAtIndex(1)
        mouseClick(option, option.width / 2, option.height / 2)

        tryVerify(() => !editor.editing)
        compare(commits, ["Beta"])
        compare(editor.selectedValue, "Beta")
    }

    function test_escapeCancelsDraftAndLegacyValuesRemainSelectable() {
        let commitCount = 0
        let cancelCount = 0
        editor.commitRequested.connect(() => ++commitCount)
        editor.cancelRequested.connect(() => ++cancelCount)

        editor.beginEdit("Legacy")
        verify(editor.editing)
        compare(editor.currentText, "Legacy")
        compare(editor.displayOptions, ["Alpha", "Beta", "Gamma", "Legacy"])
        editor.currentIndex = 1
        editor.forceActiveFocus()
        keyClick(Qt.Key_Escape)

        tryVerify(() => !editor.editing)
        compare(editor.currentText, "Legacy")
        compare(commitCount, 0)
        compare(cancelCount, 1)
    }

    function test_actionMenuEmitsChoiceWithoutCommittingCellValue() {
        editor.actionMenu = true
        let chosen = ""
        let commitCount = 0
        editor.actionSelected.connect(value => chosen = value)
        editor.commitRequested.connect(() => ++commitCount)

        editor.options = []
        verify(!editor.beginEdit("Current value"))
        verify(!editor.editing)

        editor.options = ["Alpha", "Beta", "Gamma"]
        verify(editor.beginEdit("Current value"))
        compare(editor.currentIndex, -1)
        compare(editor.displayText, "Current value")
        verify(editor.acceptSelection(2))

        compare(chosen, "Gamma")
        compare(commitCount, 0)
        verify(!editor.editing)
    }
}
