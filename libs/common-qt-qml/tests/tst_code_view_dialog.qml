import QtQuick
import QtTest

TestCase {
    id: testCase
    name: "CodeViewDialog"
    when: windowShown
    width: 900
    height: 700

    function createDialog() {
        const component = Qt.createComponent("../CommonUi/CodeViewDialog.qml")
        compare(component.status, Component.Ready, component.errorString())
        return createTemporaryObject(component, testCase)
    }

    function test_showTextSetsContentLanguageAndTitle() {
        const dialog = createDialog()
        verify(dialog !== null)

        dialog.showText("let answer = 42;", "JavaScript", "Source")
        tryVerify(() => dialog.visible)
        compare(dialog.heading, "Source")
        compare(dialog.codeText, "let answer = 42;")
        compare(dialog.syntaxLanguage, "JavaScript")
        compare(dialog.codeEditor.text, "let answer = 42;")
        compare(dialog.codeEditor.readOnly, true)
        compare(dialog.codeEditor.wrapLines, false)
        dialog.close()
    }

    function test_showJsonFormatsIndentedTextAndUsesDefaultTitle() {
        const dialog = createDialog()
        verify(dialog !== null)

        dialog.showJson({ ok: true, count: 2 })
        tryVerify(() => dialog.visible)
        compare(dialog.heading, "Raw JSON")
        compare(dialog.syntaxLanguage, "JSON")
        verify(dialog.codeText.includes('\n  "ok": true,'))
        verify(dialog.codeText.includes('\n  "count": 2'))
        compare(dialog.codeEditor.text, dialog.codeText)
        dialog.close()
    }

    function test_copyButtonCopiesWholeDocumentAndCloseButtonDismisses() {
        const dialog = createDialog()
        verify(dialog !== null)
        let copiedText = ""
        dialog.clipboard = {
            copyText: function(text) {
                copiedText = text
                return true
            }
        }
        dialog.showText("first line\nsecond line", "", "Copy fixture")
        tryVerify(() => dialog.visible)

        compare(dialog.copyButton.Accessible.name, "Copy code to clipboard")
        compare(dialog.closeButton.Accessible.name, "Close code dialog")
        mouseClick(dialog.copyButton)
        compare(copiedText, "first line\nsecond line")
        tryVerify(() => dialog.copyButton.showingFeedback)

        mouseClick(dialog.closeButton)
        tryVerify(() => !dialog.visible)
    }

    function test_copyFailureIsReported() {
        const dialog = createDialog()
        verify(dialog !== null)
        dialog.clipboard = { copyText: function() { return false } }
        let completed = null
        dialog.copyCompleted.connect(succeeded => completed = succeeded)
        dialog.showText("not copied", "", "Copy failure")
        tryVerify(() => dialog.visible)

        mouseClick(dialog.copyButton)
        compare(completed, false)
        compare(dialog.copyButton.text, "Copy failed")
        dialog.close()
    }
}
