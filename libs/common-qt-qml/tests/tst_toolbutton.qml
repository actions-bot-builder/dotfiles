import QtQuick
import QtQuick.Window
import QtTest

TestCase {
    id: testCase
    name: "CommonUiToolButton"
    when: windowShown

    function create(source) {
        const host = Qt.createQmlObject(source, testCase, "tst_toolbutton")
        verify(host !== null, "did not instantiate tool button fixture")
        tryVerify(() => host.active)
        return host
    }

    function toolButtonComponent() {
        const component = Qt.createComponent(Qt.resolvedUrl("../CommonUi/ToolButton.qml"))
        if (component.status === Component.Loading)
            tryVerify(() => component.status !== Component.Loading, 3000)
        verify(component.status === Component.Ready, component.errorString())
        return component
    }

    function createMenu(host) {
        const menu = Qt.createQmlObject("import QtQuick.Controls as QQC\n"
                                        + "QQC.Menu { QQC.MenuItem { text: 'Popup Item 1' } "
                                        + "QQC.MenuItem { text: 'Popup Item 2' } }",
                                        host, "tst_toolbutton_menu")
        verify(menu !== null)
        return menu
    }

    function test_regularAndAutoRaiseModesUseSharedButtonStyles() {
        const host = create("import QtQuick.Window\nWindow { width: 360; height: 100; visible: true }")
        const component = toolButtonComponent()
        const regular = component.createObject(host.contentItem,
                                               { text: "ToolButton", x: 8, y: 8 })
        const raised = component.createObject(host.contentItem,
                                              { text: "AutoRaise", autoRaise: true, x: 180, y: 8 })
        verify(regular !== null && raised !== null)

        compare(regular.variant, "default")
        compare(raised.variant, "flat")
        verify(regular.compact)
        verify(raised.compact)
        const hoverSurface = findChild(raised, "toolButtonAutoRaiseHoverSurface")
        verify(hoverSurface !== null)
        verify(!hoverSurface.visible)
        mouseMove(raised, raised.width / 2, raised.height / 2)
        tryVerify(() => hoverSurface.visible)

        let regularClicks = 0
        let raisedClicks = 0
        regular.clicked.connect(() => regularClicks += 1)
        raised.clicked.connect(() => raisedClicks += 1)
        regular.click()
        raised.click()
        compare(regularClicks, 1)
        compare(raisedClicks, 1)
        host.destroy()
    }

    function test_instantPopupOpensMenuOnButtonClick() {
        const host = create("import QtQuick.Window\nWindow { width: 360; height: 120; visible: true }")
        const menu = createMenu(host)
        const button = toolButtonComponent().createObject(host.contentItem, {
            text: "Menu Action", popupMode: 3, menu: menu, x: 8, y: 8
        })
        verify(button !== null)
        let clickCount = 0
        button.clicked.connect(() => clickCount += 1)

        compare(button.popupMode, 3) // ToolButton.InstantPopup
        button.click()
        tryVerify(() => menu.opened)
        compare(clickCount, 1)
        menu.close()
        host.destroy()
    }

    function test_menuButtonAndDelayedPopupModesOpenFromTheirOwnGestures() {
        const host = create("import QtQuick.Window\nWindow { width: 360; height: 120; visible: true }")
        const menu = createMenu(host)
        const button = toolButtonComponent().createObject(host.contentItem, {
            text: "Menu Action", popupMode: 2, menu: menu, x: 8, y: 8
        })
        verify(button !== null)

        compare(button.popupMode, 2) // ToolButton.MenuButtonPopup
        verify(button.menu === menu)
        mouseClick(button, button.width - 4, button.height / 2, Qt.LeftButton)
        tryVerify(() => menu.opened)
        menu.close()

        button.popupMode = 1 // ToolButton.DelayedPopup
        button.delayedPopupInterval = 30
        mousePress(button, button.width / 2, button.height / 2, Qt.LeftButton)
        tryVerify(() => menu.opened, 1000)
        mouseRelease(button, button.width / 2, button.height / 2, Qt.LeftButton)
        menu.close()

        button.popupMode = 0 // ToolButton.NoPopup
        button.click()
        wait(20)
        verify(!menu.opened)
        host.destroy()
    }
}
