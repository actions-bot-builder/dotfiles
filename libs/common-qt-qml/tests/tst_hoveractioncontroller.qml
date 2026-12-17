import QtQuick
import QtTest

TestCase {
    id: testCase
    name: "HoverActionController"

    function createController(delayMs) {
        const component = Qt.createComponent(Qt.resolvedUrl("../CommonUi/HoverActionController.qml"))
        verify(component.status === Component.Ready, component.errorString())
        const controller = component.createObject(testCase, { delayMs: delayMs || 40 })
        verify(controller !== null, "HoverActionController did not instantiate")
        return controller
    }

    function test_startRestartsDelayAndUsesLatestPosition() {
        const controller = createController(180)
        const positions = []
        let cancelled = 0
        controller.callback = (position) => positions.push(position)
        controller.cancelHandler = () => ++cancelled

        verify(controller.start(Qt.point(10, 10)))
        wait(40)
        verify(controller.start(Qt.point(40, 50)))
        compare(cancelled, 1)
        verify(controller.isPending())
        wait(40)
        compare(positions.length, 0)
        wait(160)
        compare(positions.length, 1)
        compare(positions[0].x, 40)
        compare(positions[0].y, 50)
        verify(!controller.isPending())

        controller.destroy()
    }

    function test_watchedMoveRestartsDelayAndUpdatesPosition() {
        const controller = createController(180)
        const positions = []
        let cancelled = 0
        controller.callback = (position) => positions.push(position)
        controller.cancelHandler = () => ++cancelled
        controller.watch()

        verify(controller.handleEnter(Qt.point(1, 2)))
        wait(40)
        verify(controller.handleMouseMove(Qt.point(30, 40)))
        compare(cancelled, 1)
        wait(40)
        compare(positions.length, 0)
        wait(160)
        compare(positions.length, 1)
        compare(positions[0].x, 30)
        compare(positions[0].y, 40)

        controller.destroy()
    }

    function test_leaveCancelsPendingWorkAndRunsCancelHandler() {
        const controller = createController(30)
        let fired = 0
        let cancelled = 0
        controller.callback = () => ++fired
        controller.cancelHandler = () => ++cancelled
        controller.watch()

        verify(controller.handleEnter(Qt.point(3, 4)))
        verify(controller.handleLeave())
        verify(!controller.isPending())
        compare(cancelled, 1)
        wait(50)
        compare(fired, 0)

        controller.destroy()
    }

    function test_unwatchedEventsAreIgnoredAndUnwatchCancels() {
        const controller = createController(30)
        verify(!controller.handleEnter(Qt.point(0, 0)))
        controller.watch()
        verify(controller.handleEnter(Qt.point(0, 0)))
        controller.unwatch()
        verify(!controller.isPending())
        verify(!controller.handleMouseMove(Qt.point(1, 1)))
        controller.destroy()
    }
}
