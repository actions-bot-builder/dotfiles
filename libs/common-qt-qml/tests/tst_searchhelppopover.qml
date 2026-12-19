import QtQuick
import QtQuick.Window
import QtTest
import CommonUi

TestCase {
    id: testCase
    name: "SearchHelpPopover"

    Window {
        id: hostWindow

        width: 640
        height: 480
        visible: false
        color: Theme.window

        property alias helpPopover: popover
        property alias helpAnchor: anchor
        property alias outsideTargetItem: outsideTarget

        Rectangle {
            id: outsideTarget
            objectName: "outsideTarget"
            x: 4
            y: 4
            width: 24
            height: 24
            color: "transparent"
        }

        Rectangle {
            id: anchor
            objectName: "searchHelpAnchor"
            x: 32
            y: 32
            width: 80
            height: 24
            color: "transparent"
        }

        SearchHelpPopover {
            id: popover
            objectName: "searchHelpPopover"
        }
    }

    SignalSpy {
        id: dismissedSpy
        target: hostWindow.helpPopover
        signalName: "dismissed"
    }

    function prepare() {
        hostWindow.visible = false
        hostWindow.width = 640
        hostWindow.height = 480
        hostWindow.helpPopover.close()
        hostWindow.helpPopover.preferredWidth = 560
        hostWindow.helpPopover.preferredHeight = 420
        hostWindow.helpPopover.setHtml("<p>title:anime</p>")
        dismissedSpy.clear()
        hostWindow.visible = true
        wait(0)
    }

    function openPopover() {
        hostWindow.helpPopover.showBelow(hostWindow.helpAnchor)
        tryVerify(() => hostWindow.helpPopover.opened)
    }

    function test_openCloseAndHtmlContent() {
        prepare()
        verify(!hostWindow.helpPopover.opened)
        hostWindow.helpPopover.setHtml("<h3>Search syntax</h3><p>title:anime</p>")
        openPopover()

        verify(hostWindow.helpPopover.browser.text.includes("Search syntax"))
        verify(hostWindow.helpPopover.browser.text.includes("title:anime"))
        hostWindow.helpPopover.close()
        tryVerify(() => !hostWindow.helpPopover.opened)
        compare(dismissedSpy.count, 1)
    }

    function test_examplesAreSelectableReadOnlyAndThemeTokensExpand() {
        prepare()
        hostWindow.helpPopover.setHtml("<p style=\"color:@muted\">title:anime</p>")
        openPopover()

        verify(hostWindow.helpPopover.browser.readOnly)
        verify(hostWindow.helpPopover.browser.selectByMouse)
        verify(hostWindow.helpPopover.browser.persistentSelection)
        verify(hostWindow.helpPopover.browser.text.indexOf("@muted") === -1)
        verify(hostWindow.helpPopover.themedHtml("@muted").indexOf(String(Theme.muted)) !== -1)
        compare(hostWindow.helpPopover.themedHtml("@button-bg"), String(Theme.button))
        compare(hostWindow.helpPopover.themedHtml("@button-hover-bg"), String(Theme.selectionHover))
        compare(hostWindow.helpPopover.themedHtml("@button-bg-extra"), "@button-bg-extra")
        compare(Theme.resolveTokens("@radius @space-8"),
                String(Theme.radius) + "px " + String(Theme.space8) + "px")
        compare(Theme.resolveTokens("@button-bg"), String(Theme.button))

        const contentBeforeKeyPress = hostWindow.helpPopover.browser.text
        hostWindow.helpPopover.browser.select(0, 11)
        compare(hostWindow.helpPopover.browser.selectedText, "title:anime")
        keySequence("X")
        compare(hostWindow.helpPopover.browser.text, contentBeforeKeyPress)
        compare(hostWindow.helpPopover.browser.selectedText, "title:anime")
    }

    function test_escapeDismisses() {
        prepare()
        openPopover()

        keySequence("Escape")
        tryVerify(() => !hostWindow.helpPopover.opened)
        compare(dismissedSpy.count, 1)
    }

    function test_pressOutsideDismisses() {
        prepare()
        openPopover()

        mouseClick(hostWindow.outsideTargetItem, hostWindow.outsideTargetItem.width / 2,
                   hostWindow.outsideTargetItem.height / 2)
        tryVerify(() => !hostWindow.helpPopover.opened)
        compare(dismissedSpy.count, 1)
    }

    function test_showBelowClampsAndFlipsWithinWindow() {
        prepare()
        hostWindow.helpAnchor.x = 580
        hostWindow.helpAnchor.y = 440
        openPopover()

        compare(hostWindow.helpPopover.width, 560)
        compare(hostWindow.helpPopover.height, 420)
        verify(hostWindow.helpPopover.x >= 0)
        verify(hostWindow.helpPopover.x + hostWindow.helpPopover.width <= hostWindow.width)
        verify(hostWindow.helpPopover.y >= 0)
        verify(hostWindow.helpPopover.y + hostWindow.helpPopover.height <= hostWindow.height)
        verify(hostWindow.helpPopover.y < hostWindow.helpAnchor.y,
               "popover did not flip above the bottom-edge anchor")
    }

    function test_sizeShrinksToSmallWindow() {
        prepare()
        hostWindow.visible = false
        hostWindow.width = 440
        hostWindow.height = 300
        hostWindow.helpAnchor.x = 16
        hostWindow.helpAnchor.y = 16
        hostWindow.visible = true
        wait(0)
        openPopover()

        verify(hostWindow.helpPopover.width <= hostWindow.width - 2 * hostWindow.helpPopover.edgeMargin,
               "width %1 exceeds window width %2".arg(hostWindow.helpPopover.width).arg(hostWindow.width))
        verify(hostWindow.helpPopover.height <= hostWindow.height - 2 * hostWindow.helpPopover.edgeMargin,
               "height %1 exceeds window height %2".arg(hostWindow.helpPopover.height).arg(hostWindow.height))
        verify(hostWindow.helpPopover.x + hostWindow.helpPopover.width <= hostWindow.width)
        verify(hostWindow.helpPopover.y + hostWindow.helpPopover.height <= hostWindow.height)
    }

    function cleanup() {
        hostWindow.helpPopover.close()
        hostWindow.visible = false
    }
}
