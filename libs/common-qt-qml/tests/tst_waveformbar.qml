import QtQuick
import QtQuick.Window
import QtTest
import CommonUi

TestCase {
    id: testCase
    name: "CommonUiWaveformBar"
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
        id: barComponent
        WaveformBar {
            width: 300
            height: 60
            durationMs: 100000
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

    function test_progressAndTimeMappingClampToTheDuration() {
        const bar = barComponent.createObject(host)
        bar.positionMs = 25000
        compare(bar.progress, 0.25)
        compare(bar.timeAt(150), 50000)

        bar.positionMs = 250000
        compare(bar.progress, 1)
        compare(bar.timeAt(1000), 100000)
        bar.positionMs = -5000
        compare(bar.progress, 0)
        compare(bar.timeAt(-20), 0)

        bar.durationMs = 0
        compare(bar.progress, 0)
        compare(bar.timeAt(150), 0)
        bar.destroy()
    }

    function test_clickReleaseSeeksToTheClickedTime() {
        const bar = barComponent.createObject(host)
        const seeks = []
        bar.seekRequested.connect(function(ms) { seeks.push(ms) })

        mousePress(bar, 150, bar.height / 2)
        mouseRelease(bar, 150, bar.height / 2)

        compare(seeks.length, 1)
        compare(seeks[0], 50000)
        compare(bar.positionMs, 50000)
        bar.destroy()
    }

    function test_dragSeeksWhenRangeSelectionIsOff() {
        const bar = barComponent.createObject(host, { rangeSelectionEnabled: false })
        const seeks = []
        const ranges = []
        bar.seekRequested.connect(function(ms) { seeks.push(ms) })
        bar.rangeSelected.connect(function(start, end) { ranges.push([start, end]) })

        mousePress(bar, 30, bar.height / 2)
        mouseMove(bar, 240, bar.height / 2)
        mouseRelease(bar, 240, bar.height / 2)

        compare(ranges.length, 0)
        compare(seeks.length, 1)
        compare(seeks[0], 80000)
        compare(bar.hasSelection, false)
        bar.destroy()
    }

    function test_externalPositionBindingSurvivesSeek() {
        const bar = barComponent.createObject(host, { externalPosition: true })
        const seeks = []
        bar.seekRequested.connect(function(ms) { seeks.push(ms) })

        mousePress(bar, 150, bar.height / 2)
        mouseRelease(bar, 150, bar.height / 2)
        compare(seeks.length, 1)
        compare(bar.positionMs, 0)
        bar.positionMs = 25000
        compare(bar.progress, 0.25)
        bar.destroy()
    }

    function test_loopPointsAreOrderedAndClearable() {
        const bar = barComponent.createObject(host)
        bar.setLoopPoints(70000, 20000)
        compare(bar.loopAMs, 20000)
        compare(bar.loopBMs, 70000)

        bar.setLoopPoints(15000, -1)
        compare(bar.loopAMs, 15000)
        compare(bar.loopBMs, -1)

        bar.setLoopPoints(-1, -1)
        compare(bar.loopAMs, -1)
        compare(bar.loopBMs, -1)
        bar.destroy()
    }

    function test_timestampOverlayFollowsPlayheadAndHover() {
        const bar = barComponent.createObject(host)
        const label = findChild(bar, "waveformTimestampLabel")
        verify(label)
        compare(bar.timestampVisible, false)
        compare(label.visible, false)

        bar.timestampVisible = true
        bar.positionMs = 25000
        compare(label.visible, true)
        compare(label.opacity, 0.35)
        compare(bar.displayedTimestamp, "0:25")
        compare(label.text, "0:25")

        mouseMove(bar, 225, bar.height / 2)
        tryVerify(() => bar.hoverX >= 0)
        compare(bar.displayedTimestamp, "1:15")
        compare(label.text, "1:15")

        mouseMove(host.contentItem, 400, 200)
        tryCompare(bar, "hoverX", -1)
        compare(bar.displayedTimestamp, "0:25")
        compare(label.text, "0:25")
        bar.destroy()
    }
}
