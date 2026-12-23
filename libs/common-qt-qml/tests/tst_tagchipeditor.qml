import QtQuick
import QtQuick.Window
import QtTest
import CommonUi

TestCase {
    id: testCase
    name: "CommonUiTagChipEditor"
    when: windowShown

    Component {
        id: hostComponent
        Window {
            width: 640
            height: 480
            visible: true
        }
    }

    Component {
        id: editorComponent
        TagChipEditor {
            width: 400
        }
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

    function descendants(item, out) {
        if (!item || item.children === undefined)
            return out
        for (let i = 0; i < item.children.length; ++i) {
            const child = item.children[i]
            out.push(child)
            descendants(child, out)
        }
        return out
    }

    function test_tagsAreNormalizedWithoutDuplicates() {
        const editor = editorComponent.createObject(host)
        editor.tags = ["#Rock", " rock ", "", "Jazz", "jazz"]
        wait(0)
        compare(editor.tags.length, 2)
        compare(editor.tags[0], "Rock")
        compare(editor.tags[1], "Jazz")
        editor.destroy()
    }

    function test_addRemoveEmitsAndUndoRedoRestores() {
        const editor = editorComponent.createObject(host)
        editor.tags = ["Rock", "Jazz"]
        const emitted = []
        editor.tagsEdited.connect(function(tags) { emitted.push(tags) })

        verify(editor.addTag("#Pop"))
        compare(editor.tags.length, 3)
        compare(editor.tags[2], "Pop")
        compare(emitted.length, 1)

        verify(!editor.addTag("pop"))
        editor.editable = false
        verify(!editor.addTag("Metal"))
        editor.editable = true

        verify(editor.removeTag(1))
        compare(editor.tags.join(","), "Rock,Pop")
        verify(editor.canUndo)
        verify(editor.undo())
        compare(editor.tags.join(","), "Rock,Jazz,Pop")
        verify(editor.canRedo)
        verify(editor.redo())
        compare(editor.tags.join(","), "Rock,Pop")
        editor.destroy()
    }

    function test_undoStackRespectsItsLimit() {
        const editor = editorComponent.createObject(host)
        editor.tags = ["A"]
        editor.maxUndoSteps = 2
        verify(editor.addTag("B"))
        verify(editor.addTag("C"))
        verify(editor.addTag("D"))
        compare(editor.undoStack.length, 2)
        compare(editor.tags.join(","), "A,B,C,D")
        editor.destroy()
    }

    function test_suggestionsFilterOutExistingTags() {
        const editor = editorComponent.createObject(host)
        editor.tags = ["Rock"]
        editor.suggestions = ["Rock", "Roll", "Jazz"]

        let field = null
        const items = descendants(editor, [])
        for (let i = 0; i < items.length; ++i) {
            if (items[i].placeholderText === qsTr("Add tag…"))
                field = items[i]
        }
        verify(field !== null)

        field.text = "ro"
        compare(editor.matchingSuggestions.length, 1)
        compare(editor.matchingSuggestions[0], "Roll")

        field.text = ""
        compare(editor.matchingSuggestions.length, 0)
        editor.destroy()
    }

    function test_commaAddsEveryTypedTag() {
        const editor = editorComponent.createObject(host)
        editor.tags = ["Rock"]
        let field = null
        const items = descendants(editor, [])
        for (let i = 0; i < items.length; ++i) {
            if (items[i].placeholderText === qsTr("Add tag…"))
                field = items[i]
        }
        verify(field !== null)

        field.text = "Pop,Rock"
        field.forceActiveFocus()
        keyClick(Qt.Key_Comma)
        compare(editor.tags.join(","), "Rock,Pop")
        compare(field.text, "")
        editor.destroy()
    }
}
