import QtQuick
import QtTest
import CommonUi

TestCase {
    id: testCase
    name: "FindBar"
    when: windowShown

    Window {
        id: hostWindow

        visible: true
        width: 440
        height: 240
        property alias editor: editorItem

        CodeEditor {
            id: editorItem
            anchors.fill: parent
            text: "Alpha beta ALPHA"
            syntaxLanguage: "C++"
        }
    }

    QtObject {
        id: limitedHighlighter
        property string searchText: ""
        property var searchMatches: []
        property int currentSearchMatch: -1
        property bool searchLimited: true
    }

    QtObject {
        id: limitedEditor
        property var nativeHighlighter: limitedHighlighter
        property int cursorPosition: 0
        signal textChanged()
    }

    FindBar {
        id: limitFindBar
        targetEditor: limitedEditor
    }

    function test_ctrlFSearchNavigationAndEscape() {
        const editor = hostWindow.editor
        const findBar = findChild(editor, "findBar")
        verify(findBar !== null)
        const searchField = findChild(findBar, "searchEdit")
        verify(searchField !== null)
        const textEdit = findChild(editor, "codeEditorTextEdit")
        verify(textEdit !== null)

        hostWindow.requestActivate()
        tryVerify(() => hostWindow.active)
        editor.forceActiveFocus()
        tryVerify(() => editor.editorActiveFocus)
        keyClick(Qt.Key_F, Qt.ControlModifier)
        tryCompare(findBar, "visible", true)
        verify(searchField.activeFocus)
        compare(searchField.selectedText, "")

        searchField.text = "alpha"
        tryCompare(findBar, "matchCount", 2, 2000)
        compare(findBar.currentMatch, 0)
        compare(editor.text.slice(editor.selectionStart, editor.selectionEnd), "Alpha")
        verify(editor.findSelectionPaletteActive)
        compare(editor.findSelectionColor.toString(), Theme.accent.toString())
        compare(editor.findSelectedTextColor.toString(), findBar.contrastInk(Theme.accent).toString())

        // Ctrl+F while the bar owns focus selects the current query for quick replacement.
        verify(searchField.activeFocus)
        keyClick(Qt.Key_F, Qt.ControlModifier)
        compare(searchField.selectedText, "alpha")

        findBar.findPrevious()
        compare(findBar.currentMatch, 1)
        compare(editor.text.slice(editor.selectionStart, editor.selectionEnd), "ALPHA")
        findBar.findNext()
        compare(findBar.currentMatch, 0)
        compare(editor.text.slice(editor.selectionStart, editor.selectionEnd), "Alpha")

        searchField.text = "missing"
        tryCompare(findBar, "counterText", "No results", 2000)
        compare(findBar.matchCount, 0)

        keyClick(Qt.Key_Escape)
        tryCompare(findBar, "visible", false)
        compare(editor.nativeHighlighter.searchText, "")
        compare(editor.nativeHighlighter.searchMatches.length, 0)
        verify(!editor.findSelectionPaletteActive)
        compare(editor.findSelectionColor.toString(), Theme.selection.toString())
        compare(editor.findSelectedTextColor.toString(), Theme.text.toString())
        verify(editor.editorActiveFocus)
    }

    function test_searchLimitIsVisibleAndAccessible() {
        const searchField = findChild(limitFindBar, "searchEdit")
        const counter = findChild(limitFindBar, "findMatchCounter")
        verify(searchField !== null)
        verify(counter !== null)

        searchField.text = "needle"
        verify(limitFindBar.searchLimited)
        compare(limitFindBar.counterText, "File too large")
        compare(counter.Accessible.name, "Find is limited to files up to one million characters")
    }
}
