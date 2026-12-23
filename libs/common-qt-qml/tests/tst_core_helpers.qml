import QtQuick
import QtTest

TestCase {
    id: testCase
    name: "CoreHelpers"

    function createHelper(fileName, initialProperties) {
        const component = Qt.createComponent(Qt.resolvedUrl("../CommonUi/" + fileName + ".qml"))
        compare(component.status, Component.Ready, component.errorString())
        const helper = component.createObject(testCase, initialProperties || ({}))
        verify(helper !== null, fileName + " did not instantiate")
        return helper
    }

    function test_debouncerCoalescesCallsAndRunsTheLatestCallback() {
        let calls = []
        const debouncer = createHelper("Debouncer", { interval: 70 })

        debouncer.call(() => calls.push("first"))
        debouncer.call(() => calls.push("second"))
        debouncer.call(() => calls.push("latest"))
        verify(debouncer.isPending())
        tryCompare(debouncer, "pending", false, 1500)

        compare(calls, ["latest"])
        compare(debouncer.interval, 70)
        debouncer.destroy()
    }

    function test_debouncerCancelDropsCallbackAndReportsPendingState() {
        let calls = 0
        const debouncer = createHelper("Debouncer", { interval: 60 })
        debouncer.call(() => calls += 1)

        verify(debouncer.cancel())
        verify(!debouncer.cancel())
        verify(!debouncer.isPending())
        wait(100)
        compare(calls, 0)
        debouncer.destroy()
    }

    function test_debouncerZeroIntervalRunsImmediatelyAndChangingToZeroCancels() {
        let calls = 0
        const debouncer = createHelper("Debouncer", { interval: 0 })
        debouncer.call(() => calls += 1)
        compare(calls, 1)
        verify(!debouncer.pending)

        debouncer.setInterval(80)
        debouncer.call(() => calls += 1)
        verify(debouncer.pending)
        debouncer.setInterval(0)
        verify(!debouncer.pending)
        wait(100)
        compare(calls, 1)

        debouncer.interval = -10
        compare(debouncer.interval, 0)
        debouncer.destroy()
    }

    function test_lazyReloaderRestartsTheDelayForBurstTriggers() {
        let reloads = 0
        const reloader = createHelper("LazyReloader", {
            delay: 100,
            reloadCallback: () => reloads += 1
        })

        reloader.trigger()
        wait(55)
        reloader.trigger()
        verify(reloader.isPending())
        wait(65)
        compare(reloads, 0)
        tryCompare(reloader, "pending", false, 1500)
        compare(reloads, 1)
        verify(!reloader.isPending())
        reloader.destroy()
    }

    function test_lazyReloaderCancellationDelayChangesAndZeroDelay() {
        let reloads = 0
        const reloader = createHelper("LazyReloader", {
            delay: 80,
            reloadCallback: () => reloads += 1
        })

        reloader.trigger()
        verify(reloader.cancel())
        verify(!reloader.cancel())
        wait(100)
        compare(reloads, 0)

        reloader.setDelay(25)
        compare(reloader.delay, 25)
        reloader.trigger()
        wait(10)
        reloader.setDelay(0)
        verify(!reloader.pending)
        wait(40)
        compare(reloads, 0)

        reloader.trigger()
        compare(reloads, 1)
        verify(!reloader.pending)
        reloader.destroy()
    }

    function test_lazyReloaderWithoutCallbackDoesNotQueueWork() {
        const reloader = createHelper("LazyReloader", { delay: 30 })
        reloader.trigger()
        verify(!reloader.pending)
        verify(!reloader.cancel())
        reloader.destroy()
    }

    function test_querySequenceDropsSupersededAndInvalidatedTokens() {
        const sequence = createHelper("QuerySequence")
        compare(sequence.current(), 0)
        compare(sequence.currentToken, 0)

        const first = sequence.next()
        const second = sequence.next()
        compare(first, 1)
        compare(second, 2)
        compare(sequence.current(), second)
        compare(sequence.currentToken, second)
        verify(!sequence.isCurrent(first))
        verify(sequence.isCurrent(second))
        verify(!sequence.isCurrent(0))

        sequence.invalidate()
        verify(!sequence.isCurrent(second))
        const afterInvalidation = sequence.next()
        verify(sequence.isCurrent(afterInvalidation))
        verify(afterInvalidation > second)
        sequence.destroy()
    }
}
