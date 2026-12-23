pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Window
import QtTest

import "../contents/ui" as DiskUsage

TestCase {
    id: testCase
    name: "DiskUsageCard"
    when: windowShown
    property var host
    property int nestedClicks: 0

    Component {
        id: hostComponent
        Window {
            width: 400
            height: 140
            visible: true
        }
    }

    function init() {
        host = hostComponent.createObject(testCase)
        verify(host)
        tryVerify(() => host.active)
    }

    function cleanup() {
        if (host)
            host.destroy()
        host = null
    }

    Component {
        id: cardComponent
        DiskUsage.DiskUsageCard {
            x: 20
            y: 20
            width: 360
            height: 96
            disk: ({ name: "Media", failed: false, mounts: ["/mnt/My Disk"] })
        }
    }

    Component {
        id: unmountedCardComponent
        DiskUsage.DiskUsageCard {
            x: 20
            y: 20
            width: 360
            height: 96
            disk: ({ name: "Unplugged", failed: false, mounts: [] })
        }
    }

    Component {
        id: cardWithButtonComponent
        DiskUsage.DiskUsageCard {
            x: 20
            y: 20
            width: 360
            height: 96
            disk: ({ name: "Media", failed: false, mounts: ["/mnt/My Disk"] })

            Button {
                objectName: "nestedActionButton"
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                text: "Mount"
                onClicked: testCase.nestedClicks += 1
            }
        }
    }

    Component {
        id: signalSpyComponent
        SignalSpy { signalName: "openRequested" }
    }

    function test_clickEmitsMountedPathAndHoverShowsHandCursor() {
        const card = cardComponent.createObject(host.contentItem)
        verify(card)
        const hover = findChild(card, "diskUsageCardHoverHandler")
        verify(hover)
        const spy = createTemporaryObject(signalSpyComponent, testCase, { target: card })
        verify(spy && spy.valid)

        mouseMove(card, 352, 88)
        tryCompare(hover, "hovered", true)
        compare(hover.cursorShape, Qt.PointingHandCursor)

        mouseClick(card, 352, 88)
        compare(spy.count, 1)
        compare(spy.signalArguments[0][0], "/mnt/My Disk")
    }

    function test_unmountedCardDoesNotLookOrActClickable() {
        const card = unmountedCardComponent.createObject(host.contentItem)
        verify(card)
        const hover = findChild(card, "diskUsageCardHoverHandler")
        const spy = createTemporaryObject(signalSpyComponent, testCase, { target: card })
        verify(hover && spy && spy.valid)

        mouseMove(card, 352, 88)
        tryCompare(hover, "hovered", true)
        compare(hover.cursorShape, Qt.ArrowCursor)
        mouseClick(card, 352, 88)
        compare(spy.count, 0)
    }

    function test_nestedButtonDoesNotOpenTheDisk() {
        const card = cardWithButtonComponent.createObject(host.contentItem)
        verify(card)
        const button = findChild(card, "nestedActionButton")
        const spy = createTemporaryObject(signalSpyComponent, testCase, { target: card })
        verify(button && spy && spy.valid)

        nestedClicks = 0
        mouseClick(button)
        compare(nestedClicks, 1)
        compare(spy.count, 0)
    }
}
