import QtQuick
import QtTest

TestCase {
    id: testCase
    name: "StateHistory"

    function createHistory(limit) {
        const component = Qt.createComponent(Qt.resolvedUrl("../CommonUi/StateHistory.qml"))
        compare(component.status, Component.Ready, component.errorString())
        const history = component.createObject(testCase, limit === undefined ? {} : { limit: limit })
        verify(history !== null, "StateHistory did not instantiate")
        return history
    }

    function test_pushUndoRedoAndRedoInvalidation() {
        const history = createHistory()
        let changedCount = 0
        history.changed.connect(() => changedCount += 1)

        history.push("before-one")
        history.push("before-two")
        compare(history.undoCount, 2)
        compare(history.redoCount, 0)
        verify(history.canUndo)
        verify(!history.canRedo)

        compare(history.undo("after-two"), "before-two")
        compare(history.undo("after-one"), "before-one")
        compare(history.undo("unchanged"), "unchanged")
        compare(history.redo("after-one"), "after-one")
        compare(history.redo("after-two"), "after-two")
        compare(history.redo("unchanged"), "unchanged")
        compare(changedCount, 6)

        history.undo("after-two")
        history.push("new-branch")
        verify(!history.canRedo)
        compare(history.redo("new-branch"), "new-branch")
        history.destroy()
    }

    function test_limitTrimsOldestStatesInBothStacks() {
        const history = createHistory(3)
        history.push(1)
        history.push(2)
        history.push(3)
        history.setLimit(2)
        compare(history.undoEntries, [2, 3])

        compare(history.undo(4), 3)
        compare(history.undo(3), 2)
        compare(history.redoEntries, [4, 3])
        history.setLimit(1)
        compare(history.undoEntries, [])
        compare(history.redoEntries, [3])
        compare(history.redo(2), 3)
        compare(history.undoEntries, [2])
        history.destroy()
    }

    function test_pushIfChangedSupportsCustomValueComparison() {
        const history = createHistory()
        history.setComparator((left, right) => left.id === right.id)
        history.pushIfChanged({ id: 1, title: "First" })
        history.pushIfChanged({ id: 1, title: "Updated title" })
        compare(history.undoCount, 1)
        compare(history.undoEntries[0].title, "First")
        history.pushIfChanged({ id: 2, title: "Second" })
        compare(history.undoCount, 2)
        history.destroy()
    }

    function test_clearAndLimitLowerBound() {
        const history = createHistory(0)
        compare(history.limit, 1)
        history.push("only")
        compare(history.undoEntries, ["only"])
        history.clear()
        compare(history.undoCount, 0)
        compare(history.redoCount, 0)
        verify(!history.canUndo)
        verify(!history.canRedo)
        history.destroy()
    }
}
