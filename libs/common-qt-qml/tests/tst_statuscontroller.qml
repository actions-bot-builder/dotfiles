import QtQuick
import QtTest
import CommonUi

TestCase {
    id: testCase
    name: "StatusController"

    function createController(defaultText) {
        const component = Qt.createComponent(Qt.resolvedUrl("../CommonUi/StatusController.qml"))
        compare(component.status, Component.Ready, component.errorString())
        const controller = component.createObject(testCase, { defaultText: defaultText })
        verify(controller !== null, "StatusController did not instantiate")
        return controller
    }

    function test_defaultTextStickyMessagesAndManualRevert() {
        const status = createController("Ready")
        compare(status.statusText, "Ready")
        compare(status.statusColor.toString(), Theme.muted.toString())
        compare(status.currentSeverity, status.severityNeutral)
        verify(!status.messageActive)

        let shown = []
        let revertedCount = 0
        status.messageShown.connect(severity => shown.push(severity))
        status.reverted.connect(() => revertedCount += 1)

        status.showError("Failed", 0)
        compare(status.statusText, "Failed")
        compare(status.statusColor.toString(), Theme.dangerHover.toString())
        compare(status.currentSeverity, status.severityError)
        verify(status.messageActive)
        verify(!status.timerActive)

        // A persistent message remains visible when the idle text is refreshed.
        status.setDefaultText("Updated idle text")
        compare(status.statusText, "Failed")
        compare(status.statusColor.toString(), Theme.dangerHover.toString())

        status.revert()
        compare(status.statusText, "Updated idle text")
        compare(status.statusColor.toString(), Theme.muted.toString())
        compare(status.currentSeverity, status.severityNeutral)
        verify(!status.messageActive)
        compare(shown, [status.severityError])
        compare(revertedCount, 1)
        status.destroy()
    }

    function test_timedMessagesUseTheLatestDefaultText() {
        const status = createController("Ready")
        status.showSuccess("Saved", 80)
        compare(status.statusText, "Saved")
        compare(status.statusColor.toString(), Theme.successHover.toString())
        verify(status.timerActive)

        status.setDefaultText("All changes saved")
        compare(status.statusText, "Saved")
        tryCompare(status, "statusText", "All changes saved", 2000)
        compare(status.statusColor.toString(), Theme.muted.toString())
        verify(!status.messageActive)
        status.destroy()
    }

    function test_newMessageRestartsTimerAndUpdatesSeverity() {
        const status = createController("Ready")
        status.showSuccess("First", 100)
        wait(55)
        status.showWarning("Second", 260)
        compare(status.statusText, "Second")
        compare(status.statusColor.toString(), Theme.warningHover.toString())
        compare(status.currentSeverity, status.severityWarning)

        // The first timer would have expired by now if it had not been stopped.
        wait(90)
        compare(status.statusText, "Second")
        verify(status.timerActive)
        tryCompare(status, "statusText", "Ready", 2000)
        status.destroy()
    }

    function test_reentrantMessageDoesNotInheritTheOlderTimer() {
        const status = createController("Ready")
        let reentered = false
        status.messageShown.connect(severity => {
            if (!reentered && severity === status.severitySuccess) {
                reentered = true
                status.showError("Newer", 140)
            }
        })

        status.showSuccess("Older", 25)
        verify(reentered)
        compare(status.statusText, "Newer")
        compare(status.currentSeverity, status.severityError)
        wait(60)
        compare(status.statusText, "Newer")
        tryCompare(status, "statusText", "Ready", 2000)
        status.destroy()
    }

    function test_negativeTimeoutIsPersistentUntilNextMessageOrRevert() {
        const status = createController("Ready")
        status.showNeutral("Working", -1)
        wait(40)
        compare(status.statusText, "Working")
        verify(status.messageActive)
        verify(!status.timerActive)

        status.showWarning("Attention", 0)
        compare(status.statusText, "Attention")
        compare(status.statusColor.toString(), Theme.warningHover.toString())
        verify(!status.timerActive)

        status.revert()
        compare(status.statusText, "Ready")
        compare(status.statusColor.toString(), Theme.muted.toString())
        status.destroy()
    }
}
