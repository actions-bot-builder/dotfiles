import QtQuick
import QtQuick.Window
import QtTest
import CommonUi

TestCase {
    id: testCase
    name: "CommonUiSeekBar"
    when: windowShown

    Component {
        id: hostComponent
        Window {
            width: 480
            height: 240
            visible: true
        }
    }

    Component {
        id: seekComponent
        SeekBar {
            width: 200
            height: 24
            durationMs: 100000
            positionMs: 25000
        }
    }

    Component {
        id: displayOnlyHostComponent
        Item {
            width: 200
            height: 40
            property int wheelSteps: 0
            property int clicks: 0

            MouseArea {
                anchors.fill: parent
                onWheel: parent.wheelSteps += 1
                onClicked: parent.clicks += 1
            }

            SeekBar {
                anchors.fill: parent
                interactive: false
                durationMs: 100000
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
        if (host) {
            host.destroy()
            host = null
        }
    }

    function test_fractionFollowsTheBoundPosition() {
        const bar = seekComponent.createObject(host)
        compare(bar.fraction, 0.25)

        bar.positionMs = 75000
        compare(bar.fraction, 0.75)
        compare(bar.value, 75000)

        // A position outside the duration cannot paint past either end.
        bar.positionMs = 250000
        compare(bar.fraction, 1)
        bar.positionMs = -5000
        compare(bar.fraction, 0)
    }

    function test_clickSeeksToTheClickedPosition() {
        const bar = seekComponent.createObject(host)
        const seeks = []
        bar.seekRequested.connect(function(ms) { seeks.push(ms) })

        mousePress(bar, bar.width * 0.5, bar.height / 2)
        mouseRelease(bar, bar.width * 0.5, bar.height / 2)

        compare(seeks.length, 1)
        verify(Math.abs(seeks[0] - 50000) < 3000, "seeked to " + seeks[0])
    }

    function test_keyboardStepsCommitImmediately() {
        const bar = seekComponent.createObject(host)
        const seeks = []
        bar.seekRequested.connect(function(ms) { seeks.push(ms) })

        bar.forceActiveFocus()
        keyClick(Qt.Key_Right)

        compare(seeks.length, 1)
        verify(Math.abs(seeks[0] - 26000) < 1500, "stepped to " + seeks[0])
    }

    function test_disabledUntilADurationIsKnown() {
        const bar = seekComponent.createObject(host, { durationMs: 0 })
        compare(bar.enabled, false)

        const seeks = []
        bar.seekRequested.connect(function(ms) { seeks.push(ms) })
        mousePress(bar, bar.width * 0.5, bar.height / 2)
        mouseRelease(bar, bar.width * 0.5, bar.height / 2)
        compare(seeks.length, 0)
    }

    function test_nonInteractiveBarOnlyDisplays() {
        const bar = seekComponent.createObject(host, { interactive: false })
        compare(bar.enabled, false)
        const seeks = []
        bar.seekRequested.connect(function(ms) { seeks.push(ms) })

        mouseClick(bar, bar.width * 0.5, bar.height / 2)
        compare(seeks.length, 0)

        // Wheel handling belongs to the host when the bar is display-only.
        mouseWheel(bar, bar.width * 0.5, bar.height / 2, 0, 120)
        compare(seeks.length, 0)
        bar.destroy()
    }

    function test_displayOnlyBarLetsTheHostHandleWheelSteps() {
        // The taskbar bar sits inside the compact MouseArea; a disabled bar
        // must not consume the wheel, because the host turns it into seeks.
        const container = displayOnlyHostComponent.createObject(host)
        mouseWheel(container, container.width / 2, container.height / 2, 0, 120)
        compare(container.wheelSteps, 1)

        // The same disabled bar must not swallow the click that toggles the
        // taskbar popup.
        mouseClick(container, container.width / 2, container.height / 2)
        compare(container.clicks, 1)
        container.destroy()
    }

    function test_compactBarUsesTheThinSkin() {
        const bar = seekComponent.createObject(host, {
            compact: true,
            showHandle: false,
            height: 4
        })
        compare(bar.barThickness, 4)
        compare(bar.handle.visible, false)
        compare(bar.leftPadding, 0)
    }

}
