import QtQuick
import QtTest

TestCase {
    id: testCase
    name: "UndoController"

    function createController() {
        const component = Qt.createComponent(Qt.resolvedUrl("../CommonUi/UndoController.qml"))
        verify(component.status === Component.Ready,
               component.errorString())
        const controller = component.createObject(testCase)
        verify(controller !== null, "UndoController did not instantiate")
        return controller
    }

    function test_namedStacksSwitchAndKeepIndependentHistory() {
        const controller = createController()
        const ruleSnapshots = []
        const noteSnapshots = []
        const applyRule = function(snapshot) { ruleSnapshots.push(snapshot) }
        const applyNote = function(snapshot) { noteSnapshots.push(snapshot) }

        verify(controller.registerStack("rules"))
        verify(controller.registerStack("notes"))
        compare(controller.contextIds, ["rules", "notes"])
        compare(controller.activeContextId, "rules")

        verify(controller.pushCommand("rules", "rule-before", "rule-after", applyRule,
                                      { text: "Rename rule" }))
        verify(controller.pushCommand("notes", "note-before", "note-after", applyNote,
                                      { text: "Edit note" }))
        verify(controller.canUndo)
        verify(!controller.canRedo)
        compare(controller.undoText, "Undo Rename rule")

        verify(controller.setActiveStack("notes"))
        compare(controller.undoText, "Undo Edit note")
        verify(controller.undo())
        compare(noteSnapshots, ["note-before"])
        compare(ruleSnapshots, [])
        verify(controller.canRedo)
        verify(!controller.canUndo)

        verify(controller.setActiveStack("rules"))
        verify(controller.canUndo)
        verify(!controller.canRedo)
        compare(controller.undoText, "Undo Rename rule")
        verify(controller.undo())
        compare(ruleSnapshots, ["rule-before"])

        controller.destroy()
    }

    function test_undoRedoApplySnapshotsAndUpdateActionState() {
        const controller = createController()
        const applied = []
        const applySnapshot = function(snapshot) { applied.push(snapshot) }

        verify(controller.registerStack("document"))
        verify(controller.pushCommand("document", { version: 1 }, { version: 2 },
                                      applySnapshot, { text: "Edit document" }))
        compare(applied.length, 0) // The edit was already applied before recording.
        compare(controller.undoText, "Undo Edit document")

        verify(controller.undo())
        compare(applied, [{ version: 1 }])
        verify(!controller.canUndo)
        verify(controller.canRedo)
        compare(controller.redoText, "Redo Edit document")

        verify(controller.redo())
        compare(applied, [{ version: 1 }, { version: 2 }])
        verify(controller.canUndo)
        verify(!controller.canRedo)

        controller.destroy()
    }

    function test_snapshotPrepareAfterAndApplyOnFirstRedo() {
        const controller = createController()
        const applied = []
        let prepared = 0
        const applySnapshot = function(snapshot) { applied.push(snapshot) }
        const prepareAfter = function(snapshot) {
            prepared += 1
            return snapshot + "-prepared"
        }

        verify(controller.registerStack("lazy"))
        verify(controller.pushCommand("lazy", "before", "after", applySnapshot,
                                      { text: "Build result", prepareAfter: prepareAfter }))
        compare(prepared, 1)
        compare(applied, ["after-prepared"])
        verify(controller.undo())
        compare(applied, ["after-prepared", "before"])
        verify(controller.redo())
        compare(prepared, 1)
        compare(applied, ["after-prepared", "before", "after-prepared"])

        verify(controller.pushCommand("lazy", "before-2", "after-2", applySnapshot,
                                      { applyOnFirstRedo: true }))
        compare(applied[applied.length - 1], "after-2")

        controller.destroy()
    }

    function test_removalAndBranchingAreScopedToOneStack() {
        const controller = createController()
        const applied = []
        const applySnapshot = function(snapshot) { applied.push(snapshot) }

        verify(controller.registerStack("first"))
        verify(controller.registerStack("second"))
        verify(controller.pushCommand("first", "a", "b", applySnapshot))
        verify(controller.pushCommand("second", "x", "y", applySnapshot))

        verify(controller.setActiveStack("second"))
        verify(controller.undo())
        verify(controller.pushCommand("second", "x", "z", applySnapshot))
        verify(!controller.canRedo)

        verify(controller.setActiveStack("first"))
        verify(controller.canUndo)
        verify(!controller.canRedo)
        verify(controller.removeStack("first"))
        compare(controller.activeContextId, "second")
        verify(controller.canUndo)
        verify(!controller.setActiveStack("missing"))

        controller.destroy()
    }
}
