import QtQuick
import QtTest
import CommonUi

TestCase {
    id: testCase
    name: "CommonUiAutoSaveBuffer"

    function test_stagesLatestValuePerKeyAndFlushesInOrder() {
        const buffer = createTemporaryObject(bufferComponent, testCase)
        verify(buffer !== null)
        buffer.debounceInterval = 10000
        const writes = []
        buffer.commitHandler = (key, value) => writes.push(key + ":" + value)

        verify(buffer.stage("record-a", "first"))
        verify(buffer.stage("record-b", "other"))
        verify(buffer.stage("record-a", "latest"))
        compare(buffer.dirtyKeys().join(","), "record-a,record-b")
        compare(buffer.isDirty("record-a"), true)
        compare(buffer.isDirty("missing"), false)
        compare(buffer.hasPendingWrites, true)

        verify(buffer.flushNow())
        compare(writes.join(","), "record-a:latest,record-b:other")
        compare(buffer.hasPendingWrites, false)
    }

    function test_pendingValuesSurviveMissingOrFailedCommitHandler() {
        const buffer = createTemporaryObject(bufferComponent, testCase)
        verify(buffer !== null)
        buffer.debounceInterval = 10000
        buffer.stage("record-a", "kept")
        compare(buffer.flushNow(), false)
        compare(buffer.isDirty("record-a"), true)

        buffer.commitHandler = () => false
        compare(buffer.flushNow(), false)
        compare(buffer.isDirty("record-a"), true)

        const committed = []
        buffer.commitHandler = (key, value) => committed.push(key + ":" + value)
        verify(buffer.flushNow())
        compare(committed.join(","), "record-a:kept")
    }

    function test_debounceAndDiscardOperations() {
        const buffer = createTemporaryObject(bufferComponent, testCase)
        verify(buffer !== null)
        buffer.setDebounceInterval(20)
        const writes = []
        buffer.commitHandler = (key, value) => writes.push(key + ":" + value)
        buffer.stage("discard-me", "old")
        buffer.discard("discard-me")
        buffer.stage("save-me", "saved")
        tryCompare(writes, "length", 1, 1000)
        compare(writes[0], "save-me:saved")

        buffer.stage("discard-all", "pending")
        buffer.discardAll()
        compare(buffer.hasPendingWrites, false)
        wait(40)
        compare(writes.length, 1)
    }

    function test_reentrantStageSurvivesCurrentFlush() {
        const buffer = createTemporaryObject(bufferComponent, testCase)
        verify(buffer !== null)
        buffer.debounceInterval = 10000
        const writes = []
        let stagedAgain = false
        buffer.commitHandler = (key, value) => {
            writes.push(key + ":" + value)
            if (!stagedAgain) {
                stagedAgain = true
                buffer.stage("record-b", "from callback")
            }
        }

        buffer.stage("record-a", "first")
        verify(buffer.flushNow())
        compare(writes.join(","), "record-a:first")
        compare(buffer.dirtyKeys().join(","), "record-b")
        verify(buffer.flushNow())
        compare(writes.join(","), "record-a:first,record-b:from callback")
    }

    Component {
        id: bufferComponent
        AutoSaveBuffer {}
    }
}
