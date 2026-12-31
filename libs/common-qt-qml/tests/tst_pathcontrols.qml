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

    function namedChildren(item, name, found) {
        if (!item || item.children === undefined)
            return found
        for (let i = 0; i < item.children.length; ++i) {
            const child = item.children[i]
            if (child.objectName === name)
                found.push(child)
            namedChildren(child, name, found)
        }
        return found
    }

    function namedChild(item, name) {
        return namedChildren(item, name, [])[0] || null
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

    function test_listEditorActionButtonsMatchTheirFields() {
        const editor = listEditorComponent.createObject(host, {
            width: 440,
            height: 240,
            paths: ["/tmp"],
            editable: true
        })
        verify(editor !== null)

        let rowEditor = null
        let rowField = null
        let rowBrowse = null
        let removeButton = null
        let newPath = null
        let newField = null
        let newBrowse = null
        let addButton = null
        tryVerify(() => {
            rowEditor = namedChild(editor, "pathListRowEditor")
            rowField = namedChild(rowEditor, "pathInputField")
            rowBrowse = namedChild(rowEditor, "pathInputBrowseButton")
            removeButton = namedChild(editor, "pathListRemoveButton")
            newPath = namedChild(editor, "pathListNewPath")
            newField = namedChild(newPath, "pathInputField")
            newBrowse = namedChild(newPath, "pathInputBrowseButton")
            addButton = namedChild(editor, "pathListAddButton")
            return rowField !== null && rowField.height > 0
                    && newField !== null && newField.height > 0
                    && rowBrowse !== null && removeButton !== null
                    && newBrowse !== null && addButton !== null
        })

        compare(rowEditor.height, rowField.height)
        compare(rowBrowse.height, rowField.height)
        compare(removeButton.height, rowField.height)
        compare(newPath.height, newField.height)
        compare(newBrowse.height, newField.height)
        compare(addButton.height, newField.height)
        compare(rowField.height, newField.height)
    }

    function test_listEditorShowsRowsInsideAPanel() {
        const editor = listEditorComponent.createObject(host, {
            width: 440,
            height: 240,
            paths: ["/tmp"],
            editable: true
        })
        verify(editor !== null)

        let panel = null
        let rowEditor = null
        let newField = null
        tryVerify(() => {
            panel = namedChild(editor, "pathListPanel")
            rowEditor = namedChild(editor, "pathListRowEditor")
            const newPath = namedChild(editor, "pathListNewPath")
            if (newPath)
                newField = namedChild(newPath, "pathInputField")
            return panel !== null && rowEditor !== null && newField !== null
                    && panel.height > 0
        })

        compare(panel.color, Theme.surface)
        verify(panel.height >= rowEditor.height)
        verify(newField.mapToItem(editor, 0, 0).y >= panel.y + panel.height)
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
