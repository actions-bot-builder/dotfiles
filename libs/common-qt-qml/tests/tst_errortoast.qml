import QtQuick
import QtQuick.Window
import QtTest
import CommonUi

TestCase {
    id: testCase
    name: "ErrorToast"

    Window {
        id: hostWindow

        width: 380
        height: 220
        visible: false

        property alias toast: errorToast

        ErrorToast {
            id: errorToast
            objectName: "testErrorToast"
            x: 16
            y: 16
            width: parent.width - 32
        }
    }

    SignalSpy {
        id: dismissedSpy
        target: hostWindow.toast
        signalName: "dismissed"
    }

    SignalSpy {
        id: clickedSpy
        target: hostWindow.toast
        signalName: "clicked"
    }

    function prepareToast(error, timeoutMs) {
        hostWindow.visible = false
        hostWindow.toast.shown = true
        hostWindow.toast.error = error
        hostWindow.toast.timeoutMs = timeoutMs
        dismissedSpy.clear()
        clickedSpy.clear()
        hostWindow.visible = true
        wait(0)
    }

    function test_leftClickRequestsDetailsWithoutDismissing() {
        const error = { httpStatus: 503, endpoint: "/items", message: "Service unavailable" }
        prepareToast(error, 0)

        let requested = null
        hostWindow.toast.detailsRequested.connect(value => requested = value)
        mouseClick(hostWindow.toast, hostWindow.toast.width / 2, hostWindow.toast.height / 2)

        compare(requested.message, error.message)
        compare(requested.httpStatus, error.httpStatus)
        compare(clickedSpy.count, 1)
        compare(clickedSpy.signalArguments[0][0].message, error.message)
        compare(clickedSpy.signalArguments[0][0].httpStatus, error.httpStatus)
        verify(hostWindow.toast.shown, "the details click unexpectedly dismissed the toast")
        compare(dismissedSpy.count, 0)
    }

    function test_emptyMessageFallsBackAndTimeoutDismissesOnce() {
        prepareToast({ message: "" }, 30)
        compare(hostWindow.toast.message, "Request failed")

        tryVerify(() => !hostWindow.toast.shown, 1000)
        compare(dismissedSpy.count, 1)
    }

    function test_borderUsesTheCommonQtErrorTextRole() {
        prepareToast({ message: "Network error" }, 0)
        const background = hostWindow.toast.children[0]
        verify(background !== null)
        compare(background.border.color.toString(), Theme.dangerHover.toString())
    }

    function test_zeroTimeoutWaitsForExplicitDismiss() {
        prepareToast({ message: "Network error" }, 0)
        wait(60)
        verify(hostWindow.toast.shown)

        hostWindow.toast.dismiss()
        verify(!hostWindow.toast.shown)
        compare(dismissedSpy.count, 1)
        hostWindow.toast.dismiss()
        compare(dismissedSpy.count, 1, "dismissed should only be emitted once")
    }

    function cleanup() {
        hostWindow.toast.timeoutMs = 0
        hostWindow.toast.shown = false
        hostWindow.visible = false
    }
}
