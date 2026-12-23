pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Window
import QtTest
import CommonUi

TestCase {
    id: testCase
    name: "CommonUiContextMenus"

    function createHost() {
        const host = hostComponent.createObject(testCase)
        verify(host !== null)
        tryVerify(() => host.active)
        return host
    }

    function test_checkableEntriesToggleAndLeaveMenuOpen() {
        const host = createHost()
        const states = []
        host.menu.addCheckableAction("Shows", false, checked => states.push(checked))
        host.menu.open()
        tryCompare(host.menu, "visible", true)
        const item = host.menu.itemAt(0)
        verify(item !== null)

        mouseClick(item, item.width / 2, item.height / 2)

        tryVerify(() => item.checked)
        tryCompare(host.menu, "visible", true)
        compare(states.join(","), "true")
        host.destroy()
    }

    function test_regularActionsCloseAndStandardHelpersSkipEmptyPayloads() {
        const host = createHost()
        compare(host.menu.addCopyText("", "Copy"), null)
        compare(host.menu.addCopyPath(""), null)
        compare(host.menu.addCopyUrl(""), null)
        compare(host.menu.addRevealInFileManager(""), null)
        compare(host.menu.addOpenInBrowser(""), null)
        compare(host.menu.addOpenWithDialog(""), null)
        compare(host.menu.count, 0)
        verify(host.menu.empty)

        let triggered = 0
        host.menu.addAction("Refresh", () => ++triggered)
        verify(!host.menu.empty)
        host.menu.open()
        tryCompare(host.menu, "visible", true)
        const item = host.menu.itemAt(0)
        mouseClick(item, item.width / 2, item.height / 2)
        tryCompare(host.menu, "visible", false)
        compare(triggered, 1)
        host.destroy()
    }

    function test_openWithActionHandsOffToQuickHostAndCarriesIcon() {
        const host = createHost()
        let requestedPath = ""
        host.menu.openWithDialogRequested.connect(path => requestedPath = path)
        const action = host.menu.addOpenWithDialog("/virtual/document.txt")
        verify(action !== null)
        compare(action.text, "Open With…")
        compare(action.icon.name, "document-open")

        host.menu.open()
        tryCompare(host.menu, "visible", true)
        mouseClick(action, action.width / 2, action.height / 2)
        tryCompare(host.menu, "visible", false)
        compare(requestedPath, "/virtual/document.txt")
        host.destroy()
    }

    function test_submenusArePersistentByDefaultAndCanOptOut() {
        const host = createHost()
        const persistent = host.menu.addSubmenu("Columns")
        const ordinary = host.menu.addSubmenu("Actions", false)
        verify(persistent !== null)
        verify(ordinary !== null)
        compare(persistent.persistentCheckableEntries, true)
        compare(ordinary.persistentCheckableEntries, false)
        compare(persistent.title, "Columns")
        compare(ordinary.title, "Actions")
        host.destroy()
    }

    function test_execOpensAtGlobalPositionAndTakeMenuKeepsTheSamePopup() {
        const host = createHost()
        host.menu.addAction("Refresh", function() {})
        compare(host.menu.isEmpty(), false)
        compare(host.menu.takeMenu(), host.menu)
        host.menu.exec(Qt.point(20, 24))
        tryCompare(host.menu, "visible", true)
        host.menu.close()
        tryCompare(host.menu, "visible", false)
        host.destroy()
    }

    Component {
        id: hostComponent

        Window {
            id: host

            width: 240
            height: 160
            visible: true

            ContextMenuBuilder {
                id: menu
                parent: host.contentItem
            }

            property alias menu: menu
        }
    }
}
