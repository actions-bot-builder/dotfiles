import QtQuick
import QtQuick.Window
import QtTest
import CommonUi

TestCase {
    id: testCase
    name: "CommonUiPathControls"
    when: windowShown

    Component {
        id: hostComponent
        Window {
            width: 480
            height: 320
            visible: true
        }
    }

    Component {
        id: fieldComponent
        TextField {}
    }

    Component {
        id: completerComponent
        PathCompleter {}
    }

    Component {
        id: inputRowComponent
        PathInputRow {}
    }

    Component {
        id: listEditorComponent
        PathListEditor {}
    }

    property var host

    function init() {
        host = hostComponent.createObject(testCase)
        verify(host !== null)
        tryVerify(() => host.active)
    }

    function cleanup() {
        if (host) {
            host.destroy()
            host = null
        }
    }

    function test_completerAcceptsSuggestionsAndWrapsNavigation() {
        const field = fieldComponent.createObject(host)
        const completer = completerComponent.createObject(host, { target: field })
        completer.suggestions = ["/tmp/alpha", "/tmp/beta", "/tmp/gamma"]

        compare(completer.accept(9), false)
        compare(field.text, "")

        compare(completer.accept(1), true)
        compare(field.text, "/tmp/beta")
        compare(field.cursorPosition, field.text.length)

        completer.currentIndex = -1
        completer.moveSelection(1)
        compare(completer.currentIndex, 0)
        completer.moveSelection(1)
        compare(completer.currentIndex, 1)
        completer.moveSelection(-1)
        compare(completer.currentIndex, 0)
        completer.moveSelection(-1)
        compare(completer.currentIndex, 2)
    }

    function test_completerClearsWhenTheFieldIsEmpty() {
        const field = fieldComponent.createObject(host)
        const completer = completerComponent.createObject(host, { target: field })
        completer.suggestions = ["/tmp/alpha"]
        completer.currentIndex = 0

        completer.refresh()
        compare(completer.suggestions.length, 0)
        compare(completer.currentIndex, -1)
        compare(completer.popupVisible, false)
    }

    function test_inputRowValidatesExistingAndMissingPaths() {
        const directoryRow = inputRowComponent.createObject(host, { path: "/tmp" })
        compare(directoryRow.valid, true)
        compare(directoryRow.validationError, "")
        compare(directoryRow.validationKind, "directory")

        const missingRow = inputRowComponent.createObject(host, {
            path: "/tmp/commonui-does-not-exist-" + Date.now()
        })
        compare(missingRow.valid, false)
        verify(missingRow.validationError.length > 0)

        const emptyRow = inputRowComponent.createObject(host)
        compare(emptyRow.valid, false)
        compare(emptyRow.validationError, "")

        const fileRow = inputRowComponent.createObject(host, {
            path: Qt.resolvedUrl("../README.md").toString().replace("file://", ""),
            pickerMode: "file"
        })
        compare(fileRow.validationKind, "file")
        compare(fileRow.valid, true)
    }

    function test_listEditorMutatesAndUndoesWithoutDuplicates() {
        const editor = listEditorComponent.createObject(host, { paths: ["a"] })
        const seen = []
        editor.pathsEdited.connect(function(values) { seen.push(values.slice()) })

        compare(editor.addPath("b"), true)
        compare(editor.paths.length, 2)
        compare(seen.length, 1)

        compare(editor.addPath("b"), false)
        compare(editor.addPath("   "), false)
        compare(editor.addPath("  c  "), true)
        compare(editor.paths[2], "c")
        compare(editor.applyPaths(editor.paths), false)

        compare(editor.replacePath(0, "z"), true)
        compare(editor.paths[0], "z")
        compare(editor.replacePath(0, "z"), false)
        compare(editor.replacePath(7, "q"), false)

        compare(editor.movePath(0, 2), true)
        compare(editor.paths[2], "z")
        compare(editor.movePath(1, 1), false)

        compare(editor.canUndo, true)
        compare(editor.undo(), true)
        compare(editor.canRedo, true)
        compare(editor.redo(), true)

        compare(editor.removePath(0), true)
        compare(editor.paths.length, 2)

        editor.editable = false
        compare(editor.addPath("blocked"), false)
        compare(editor.removePath(0), false)
        compare(editor.movePath(0, 1), false)
    }

    function test_listEditorReplaceWithBlankRemovesTheEntry() {
        const editor = listEditorComponent.createObject(host, { paths: ["a", "b"] })
        compare(editor.replacePath(1, ""), true)
        compare(editor.paths.length, 1)
        compare(editor.paths[0], "a")
    }

    function test_listEditorUndoHistoryIsBounded() {
        const editor = listEditorComponent.createObject(host, { maxUndoSteps: 2, paths: [] })
        compare(editor.addPath("one"), true)
        compare(editor.addPath("two"), true)
        compare(editor.addPath("three"), true)
        compare(editor.undoStack.length <= 2, true)
    }
}
