pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import QtQuick.Window
import QtTest
import CommonUi

TestCase {
    id: testCase
    name: "CommonUiAsyncSearchPickerDialog"
    when: windowShown

    Component {
        id: hostComponent

        Window {
            width: 900
            height: 720
            visible: true
        }
    }

    Component {
        id: customOptions

        ColumnLayout {
            objectName: "customOptions"

            CheckBox {
                objectName: "includeArchivedOption"
                text: "Include archived items"
            }
        }
    }

    property var host

    function init() {
        host = hostComponent.createObject(testCase)
        verify(host !== null)
        tryVerify(() => host.active)
    }

    function cleanup() {
        if (host)
            host.destroy()
        host = null
    }

    function createDialog(properties) {
        const component = Qt.createComponent(Qt.resolvedUrl("../CommonUi/AsyncSearchPickerDialog.qml"))
        if (component.status === Component.Loading)
            tryVerify(() => component.status !== Component.Loading, 3000)
        verify(component.status === Component.Ready, component.errorString())
        const dialog = component.createObject(host.contentItem,
                                              Object.assign({ width: 620, height: 500 }, properties || ({})))
        verify(dialog !== null, component.errorString())
        return dialog
    }

    function populate(dialog) {
        dialog.picker.setResults([
            { key: "first", title: "First result" },
            { key: "second", title: "Second result" }
        ])
    }

    function test_enterCommitsSelectedItemAndAcceptsDialog() {
        const committed = []
        let acceptedCount = 0
        const dialog = createDialog({
            title: "Choose a record"
        })
        dialog.accepted.connect(() => ++acceptedCount)
        dialog.selectionCommitted.connect((item, key) => committed.push({ item: item, key: key }))
        populate(dialog)
        dialog.picker.setCurrentRow(1)
        compare(dialog.selectedItem.title, "Second result")
        compare(dialog.selectedKey, "second")
        dialog.open()
        tryVerify(() => dialog.visible)

        const enter = { key: Qt.Key_Return, modifiers: Qt.NoModifier, text: "\n", accepted: false }
        verify(dialog.picker.handleListKey(enter))
        verify(enter.accepted)
        compare(acceptedCount, 1)
        compare(committed.length, 1)
        compare(committed[0].item.title, "Second result")
        compare(committed[0].key, "second")
        tryVerify(() => !dialog.visible)
        dialog.destroy()
    }

    function test_selectButtonCommitsCurrentResult() {
        const committed = []
        let acceptedCount = 0
        const dialog = createDialog({})
        dialog.accepted.connect(() => ++acceptedCount)
        dialog.selectionCommitted.connect((item, key) => committed.push({ item: item, key: key }))
        populate(dialog)
        dialog.picker.setCurrentRow(0)
        verify(dialog.acceptButton.enabled)
        dialog.open()
        tryVerify(() => dialog.visible)

        mouseClick(dialog.acceptButton, Qt.LeftButton)
        compare(acceptedCount, 1)
        compare(committed.length, 1)
        compare(committed[0].item.title, "First result")
        compare(committed[0].key, "first")
        tryVerify(() => !dialog.visible)
        dialog.destroy()
    }

    function test_cancelRejectsAndOptionsContentLoadsBetweenPickerAndFooter() {
        let rejectedCount = 0
        let committedCount = 0
        const dialog = createDialog({
            optionsContent: customOptions
        })
        dialog.rejected.connect(() => ++rejectedCount)
        dialog.selectionCommitted.connect(() => ++committedCount)
        populate(dialog)
        dialog.open()
        tryVerify(() => dialog.visible)

        const option = findChild(dialog, "includeArchivedOption")
        verify(option !== null)
        compare(option.text, "Include archived items")
        verify(dialog.optionsContent === customOptions)

        mouseClick(dialog.cancelButton, Qt.LeftButton)
        compare(rejectedCount, 1)
        compare(committedCount, 0)
        tryVerify(() => !dialog.visible)
        dialog.destroy()
    }
}
