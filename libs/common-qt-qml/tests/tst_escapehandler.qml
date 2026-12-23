import QtQuick
import QtTest

TestCase {
    id: testCase
    name: "EscapeHandler"

    function createHandler(singleCallback, doubleCallback, timeoutMs) {
        const component = Qt.createComponent(Qt.resolvedUrl("../CommonUi/EscapeHandler.qml"))
        verify(component.status === Component.Ready, component.errorString())
        const handler = component.createObject(testCase, {
            singleEscapeCallback: singleCallback || null,
            doubleEscapeCallback: doubleCallback || null,
            doubleEscapeTimeoutMs: timeoutMs === undefined ? 50 : timeoutMs
        })
        verify(handler !== null, "EscapeHandler did not instantiate")
        return handler
    }

    function test_doubleEscapeWithinWindowInvokesCloseCallback() {
        let dismissed = 0
        let closed = 0
        const handler = createHandler(() => { ++dismissed; return false }, () => ++closed)

        verify(handler.handleEscape())
        verify(handler.waitingForSecondEscape)
        verify(handler.handleEscape())
        compare(dismissed, 1)
        compare(closed, 1)
        verify(!handler.waitingForSecondEscape)

        handler.destroy()
    }

    function test_handledEscapeDoesNotPrimeDoubleEscape() {
        let dismissed = 0
        let closed = 0
        const handler = createHandler(() => ++dismissed === 1, () => ++closed)

        handler.handleEscape() // Dismisses a popup and resets the close window.
        verify(!handler.waitingForSecondEscape)
        handler.handleEscape() // Starts a fresh two-press sequence.
        compare(closed, 0)
        handler.handleEscape()
        compare(closed, 1)
        compare(dismissed, 2)

        handler.destroy()
    }

    function test_timeoutAndResetRequireANewFirstPress() {
        let closed = 0
        const handler = createHandler(null, () => ++closed, 20)

        handler.handleEscape()
        wait(40)
        verify(!handler.waitingForSecondEscape)
        handler.handleEscape()
        compare(closed, 0)
        handler.reset()
        verify(!handler.waitingForSecondEscape)
        handler.handleEscape()
        handler.handleEscape()
        compare(closed, 1)

        handler.destroy()
    }
}
