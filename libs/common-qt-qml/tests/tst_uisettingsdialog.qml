import QtQuick
import QtQuick.Window
import QtTest

TestCase {
    id: testCase
    name: "CommonUiUiSettingsDialog"
    when: windowShown

    Window {
        id: hostWindow
        visible: true
        width: 720
        height: 520

        Item {
            id: hostContent
            anchors.fill: parent
        }
    }

    function createDialog(properties) {
        const component = Qt.createComponent(Qt.resolvedUrl("../CommonUi/UiSettingsDialog.qml"))
        if (component.status === Component.Loading)
            tryVerify(() => component.status !== Component.Loading, 3000)
        verify(component.status === Component.Ready, component.errorString())
        const dialog = component.createObject(hostContent, properties || ({}))
        verify(dialog !== null, component.errorString())
        wait(20)
        return dialog
    }

    function openAndGetScaleSelector(dialog) {
        hostWindow.requestActivate()
        tryVerify(() => hostWindow.active)
        dialog.open()
        tryCompare(dialog, "visible", true)
        tryVerify(() => dialog.scaleSelector !== null, 3000)
        return dialog.scaleSelector
    }

    function test_cancelLeavesStoredScaleUntouched() {
        let storedPercent = 125
        let loadApp = ""
        let saveCount = 0
        const dialog = createDialog({
            appName: "test-app",
            dialogTitle: "Interface",
            loadPercentProvider: function(appName) {
                loadApp = appName
                return storedPercent
            },
            savePercentProvider: function(appName, percent) {
                ++saveCount
                storedPercent = percent
                return true
            }
        })

        compare(dialog.uiScalePercent, 125)
        compare(loadApp, "test-app")
        const selector = openAndGetScaleSelector(dialog)
        compare(selector.percent, 125)
        selector.setPercent(180)
        compare(dialog.uiScalePercent, 180)
        verify(dialog.cancel())
        compare(saveCount, 0)
        compare(storedPercent, 125)
        verify(!dialog.visible)
        dialog.destroy()
    }

    function test_saveAcceptsAndPersistsOnlyTheCurrentPercent() {
        let saveApp = ""
        let savedPercent = -1
        let saveCount = 0
        const dialog = createDialog({
            appName: "gallery-app",
            loadPercentProvider: function(appName) { return 150 },
            savePercentProvider: function(appName, percent) {
                saveApp = appName
                savedPercent = percent
                ++saveCount
                return true
            }
        })
        const selector = openAndGetScaleSelector(dialog)
        selector.setPercent(200)
        let savedSignalCount = 0
        dialog.settingsSaved.connect(() => savedSignalCount += 1)

        verify(dialog.saveNow())
        compare(saveCount, 1)
        compare(saveApp, "gallery-app")
        compare(savedPercent, 200)
        compare(savedSignalCount, 1)
        verify(!dialog.visible)
        dialog.destroy()
    }

    function test_failedSaveKeepsDialogOpenUntilCancel() {
        let saveCount = 0
        const dialog = createDialog({
            appName: "broken-store-app",
            loadPercentProvider: function() { return 100 },
            savePercentProvider: function() {
                ++saveCount
                return false
            }
        })
        const selector = openAndGetScaleSelector(dialog)
        selector.setPercent(110)

        verify(!dialog.saveNow())
        compare(saveCount, 1)
        verify(dialog.visible)
        verify(dialog.saveError.length > 0)
        verify(dialog.cancel())
        compare(saveCount, 1)
        verify(!dialog.visible)
        dialog.destroy()
    }
}
