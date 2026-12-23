pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Window
import QtTest
import CommonUi

TestCase {
    id: testCase
    name: "CommonUiOpenWithDialog"
    when: windowShown

    Component {
        id: hostComponent
        Window {
            width: 640
            height: 480
            visible: true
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
        const component = Qt.createComponent(Qt.resolvedUrl("../CommonUi/OpenWithDialog.qml"))
        if (component.status === Component.Loading)
            tryVerify(() => component.status !== Component.Loading, 3000)
        verify(component.status === Component.Ready, component.errorString())
        const dialog = component.createObject(host.contentItem, properties || ({}))
        verify(dialog !== null, component.errorString())
        return dialog
    }

    function test_openForPathUsesDiscoveryAndShowsUnsupportedState() {
        let requestedPath = ""
        const dialog = createDialog({
            applicationProvider: function(path) {
                requestedPath = path
                return []
            }
        })

        verify(dialog.openForPath("/tmp/unknown.data"))
        compare(requestedPath, "/tmp/unknown.data")
        compare(dialog.filePath, requestedPath)
        compare(dialog.applications.length, 0)
        tryVerify(() => dialog.visible)
        verify(findChild(dialog, "openWithApplicationButton") === null)
        dialog.reject()
        tryVerify(() => !dialog.visible)
        dialog.destroy()
    }

    function test_selectingApplicationLaunchesAndAccepts() {
        const launched = []
        const chosen = []
        const records = [
            { desktopId: "org.example.editor.desktop", name: "Example Editor", icon: "accessories-text-editor" }
        ]
        const dialog = createDialog({
            applicationProvider: function(path) { return records },
            applicationLauncher: function(path, desktopId) {
                launched.push({ path: path, desktopId: desktopId })
                return true
            }
        })
        dialog.applicationChosen.connect(application => chosen.push(application))
        dialog.openForPath("/tmp/notes.txt")
        tryVerify(() => dialog.visible)
        tryVerify(() => dialog.applicationsView.itemAtIndex(0) !== null)
        const button = dialog.applicationsView.itemAtIndex(0)
        verify(button !== null)
        compare(button.text, "Example Editor")
        mouseClick(button, Qt.LeftButton)

        tryVerify(() => !dialog.visible)
        compare(launched.length, 1)
        compare(launched[0].path, "/tmp/notes.txt")
        compare(launched[0].desktopId, "org.example.editor.desktop")
        compare(chosen.length, 1)
        compare(chosen[0].name, "Example Editor")
        dialog.destroy()
    }

    function test_failedLaunchLeavesChoiceOpenAndCanBeCancelled() {
        let failedId = ""
        let cancelled = 0
        const dialog = createDialog({
            applicationProvider: function() {
                return [{ desktopId: "broken.desktop", name: "Unavailable" }]
            },
            applicationLauncher: function() { return false }
        })
        dialog.launchFailed.connect(id => failedId = id)
        dialog.cancelled.connect(() => ++cancelled)
        dialog.openForPath("/tmp/notes.txt")
        tryVerify(() => dialog.visible)

        verify(!dialog.chooseApplication("broken.desktop"))
        compare(failedId, "broken.desktop")
        verify(dialog.visible)
        dialog.reject()
        tryVerify(() => !dialog.visible)
        compare(cancelled, 1)
        dialog.destroy()
    }

    function test_hostCanHandleSelectionWithoutNativeLaunch() {
        let selected = ""
        let launchCalls = 0
        const dialog = createDialog({
            launchOnSelection: false,
            applicationProvider: function() {
                return [{ desktopId: "host.desktop", name: "Host-owned launcher" }]
            },
            applicationLauncher: function() {
                ++launchCalls
                return true
            }
        })
        dialog.applicationChosen.connect(application => selected = application.desktopId)
        dialog.openForPath("/tmp/notes.txt")
        verify(dialog.chooseApplication("host.desktop"))
        compare(selected, "host.desktop")
        compare(launchCalls, 0)
        tryVerify(() => !dialog.visible)
        dialog.destroy()
    }
}
