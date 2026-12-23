import QtQuick
import QtTest
import CommonUi

TestCase {
    id: testCase
    name: "CommonUiDragAutoScroller"

    DragAutoScroller {
        id: scroller
        edgeMargin: 12
        step: 7
        intervalMs: 5
    }

    function test_edgeRegionsEmitRepeatedScrollRequestsAndStop() {
        const requests = []
        scroller.edgeMargin = 12
        scroller.step = 7
        scroller.intervalMs = 5
        scroller.scrollRequested.connect((direction, step) => requests.push({ direction, step }))

        scroller.dragActive = true
        scroller.updatePointer(2, 100)
        tryVerify(() => requests.length > 0)
        compare(requests[0].direction, -1)
        compare(requests[0].step, 7)

        scroller.updatePointer(50, 100)
        wait(30)
        const stoppedCount = requests.length
        wait(25)
        compare(requests.length, stoppedCount)

        scroller.updatePointer(98, 100)
        tryVerify(() => requests.length > stoppedCount)
        compare(requests[requests.length - 1].direction, 1)

        scroller.stop()
        const finalCount = requests.length
        wait(25)
        compare(requests.length, finalCount)
    }

    function test_edgeAndTimerMetricsAreBounded() {
        scroller.edgeMargin = -2
        scroller.step = 0
        scroller.intervalMs = 0
        compare(scroller.edgeMargin, 0)
        compare(scroller.step, 1)
        compare(scroller.intervalMs, 1)
    }
}
