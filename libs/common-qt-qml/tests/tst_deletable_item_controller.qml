import QtQuick
import QtTest
import CommonUi

TestCase {
    id: testCase
    name: "CommonUiDeletableItemController"

    function createController(properties) {
        const component = Qt.createComponent(Qt.resolvedUrl("../CommonUi/DeletableItemController.qml"))
        if (component.status === Component.Loading)
            tryVerify(() => component.status !== Component.Loading, 3000)
        verify(component.status === Component.Ready, component.errorString())
        const controller = component.createObject(testCase, properties || ({}))
        verify(controller !== null, component.errorString())
        return controller
    }

    function test_duplicateDeleteAndRestoreAfterDeleteCompletes() {
        const deleteCompletions = []
        const restoreCompletions = []
        const deletes = []
        const restores = []
        const controller = createController({
            deleteMutation: function(id, done) {
                deletes.push(id)
                deleteCompletions.push(done)
            },
            restoreMutation: function(id, done) {
                restores.push(id)
                restoreCompletions.push(done)
            },
            titleProvider: function(id) { return "Record " + id }
        })
        const finished = []
        controller.deleteFinished.connect((id, status) => finished.push([id, status]))

        verify(controller.requestDelete("42"))
        verify(controller.isDeleteInFlight("42"))
        verify(controller.isPending("42"))
        verify(!controller.requestDelete("42"))
        compare(deletes, ["42"])

        deleteCompletions[0]("DeferredOffline")
        compare(finished.length, 1)
        compare(finished[0], ["42", "DeferredOffline"])
        verify(!controller.isDeleteInFlight("42"))
        verify(controller.isPending("42"))

        verify(controller.requestRestore("42"))
        compare(restores, ["42"])
        restoreCompletions[0]("Applied")
        verify(!controller.isPending("42"))
        controller.destroy()
    }

    function test_restoreRequestedDuringDeleteRunsExactlyOnceAfterward() {
        const deleteCompletions = []
        const restoreCompletions = []
        const restores = []
        const controller = createController({
            deleteMutation: function(id, done) { deleteCompletions.push(done) },
            restoreMutation: function(id, done) {
                restores.push(id)
                restoreCompletions.push(done)
            }
        })
        const requested = []
        controller.restoreRequested.connect(id => requested.push(id))

        verify(controller.requestDelete("item"))
        verify(controller.requestRestore("item"))
        verify(controller.requestRestore("item"))
        compare(requested, ["item", "item"])
        compare(restores.length, 0)

        deleteCompletions[0]("Applied")
        compare(restores, ["item"])
        verify(!controller.requestRestore("item"))
        compare(restores.length, 1)

        restoreCompletions[0]("Rejected")
        verify(!controller.isPending("item"))
        controller.destroy()
    }

    function test_forgetDropsToastAndIgnoresLateDeleteCompletion() {
        const deleteCompletions = []
        const finished = []
        const controller = createController({
            deleteMutation: function(id, done) { deleteCompletions.push(done) }
        })
        controller.deleteFinished.connect((id, status) => finished.push([id, status]))

        verify(controller.requestDelete("forgotten"))
        verify(controller.forget("forgotten"))
        verify(!controller.isPending("forgotten"))
        deleteCompletions[0]("Applied")
        compare(finished.length, 0)
        verify(!controller.forget("forgotten"))
        controller.destroy()
    }

    function test_confirmButtonCanBeReboundWithoutDuplicateConnections() {
        const deleteCalls = []
        const deleteCompletions = []
        const controller = createController({
            deleteMutation: function(id, done) {
                deleteCalls.push(id)
                deleteCompletions.push(done)
            },
            confirmText: "Remove this record?",
            confirmTimeoutMs: 1250
        })
        const button = Qt.createQmlObject("import CommonUi\nConfirmButton { text: 'Delete' }",
                                          testCase, "confirm-delete-button")
        verify(button !== null)

        verify(controller.bindConfirmButton(button, "first"))
        verify(controller.bindConfirmButton(button, "second"))
        compare(button.context, "second")
        compare(button.promptText, "Remove this record?")
        compare(button.timeoutMs, 1250)

        button.handleClick()
        verify(button.confirming)
        button.handleClick()
        compare(deleteCalls, ["second"])
        verify(controller.isDeleteInFlight("second"))

        deleteCompletions[0]("Applied")
        button.destroy()
        controller.destroy()
    }

    function test_confirmButtonCanUseSingleClickPolicy() {
        const deleteCalls = []
        const controller = createController({
            deleteMutation: function(id, done) {
                deleteCalls.push(id)
                done("Applied")
            },
            requireDoubleClick: false
        })
        const button = Qt.createQmlObject("import CommonUi\nConfirmButton { text: 'Delete' }",
                                          testCase, "single-click-delete-button")
        verify(controller.bindConfirmButton(button, "single"))

        button.clicked()
        compare(deleteCalls, ["single"])
        wait(0)
        verify(!button.confirming)
        button.destroy()
        controller.destroy()
    }

    function test_missingMutationCallbacksDoNotLeavePendingEntries() {
        const controller = createController({
            deleteMutation: function(id, done) { done("Applied") }
        })
        verify(controller.requestDelete("no-restore"))
        verify(!controller.isDeleteInFlight("no-restore"))
        verify(controller.requestRestore("no-restore"))
        verify(!controller.isPending("no-restore"))
        controller.destroy()
    }
}
