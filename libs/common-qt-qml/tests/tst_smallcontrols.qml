import QtQuick
import QtQuick.Window
import QtTest
import CommonUi

TestCase {
    id: testCase
    name: "CommonUiSmallControls"
    when: windowShown

    Component {
        id: hostComponent
        Window {
            width: 480
            height: 320
            visible: true
        }
    }

    Component { id: fieldComponent; TextField {} }
    Component { id: completerComponent; InlineCompleter {} }
    Component { id: labelEditComponent; InlineLabelEdit {} }
    Component { id: pillBarComponent; FilterPillBar {} }
    Component { id: toastComponent; UndoToast {} }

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

    function test_inlineCompleterUsesTheProviderThenCommits() {
        const field = fieldComponent.createObject(host)
        const completer = completerComponent.createObject(host, {
            target: field,
            completionProvider: function(prefix) {
                return prefix === "hel" ? { fullText: "hello", suffix: "lo" } : null
            }
        })

        field.text = "hel"
        field.cursorPosition = 3
        completer.refresh()
        compare(completer.completion, "hello")
        compare(completer.completionSuffix, "lo")
        compare(completer.ghostText, "lo")

        const accepted = []
        completer.suggestionAccepted.connect(function(text) { accepted.push(text) })
        compare(completer.commit(), true)
        compare(field.text, "hello")
        compare(field.cursorPosition, 5)
        compare(accepted.length, 1)
        compare(accepted[0], "hello")

        // Nothing left to complete once the full word is in the field.
        compare(completer.ghostText, "")
    }

    function test_inlineCompleterPicksTheShortestPrefixCandidate() {
        const field = fieldComponent.createObject(host)
        const completer = completerComponent.createObject(host, {
            target: field,
            prefixCandidates: ["helpful", "Help", "Helmet"]
        })

        field.text = "he"
        field.cursorPosition = 2
        completer.refresh()
        compare(completer.completion, "Help")
        compare(completer.ghostText, "lp")

        // The prefix alone is not a completion.
        field.text = "Hel"
        field.cursorPosition = 3
        completer.refresh()
        compare(completer.completion, "Help")

        field.text = "zzz"
        field.cursorPosition = 3
        completer.refresh()
        compare(completer.completion, "")
        compare(completer.ghostText, "")
    }

    function test_inlineCompleterIgnoresNonEditableTargets() {
        const field = fieldComponent.createObject(host, { readOnly: true })
        const completer = completerComponent.createObject(host, {
            target: field,
            prefixCandidates: ["hello"]
        })
        field.text = "hel"
        field.cursorPosition = 3
        completer.refresh()
        compare(completer.completion, "")
        compare(completer.commit(), false)
        compare(field.text, "hel")
    }

    function test_inlineLabelEditCommitsAndCancels() {
        const label = labelEditComponent.createObject(host, { text: "Old" })
        const committed = []
        const canceled = []
        label.committed.connect(function(value) { committed.push(value) })
        label.canceled.connect(function() { canceled.push(true) })

        compare(label.editing, false)
        label.beginEdit()
        compare(label.editing, true)
        label.commitEdit()
        compare(label.editing, false)
        compare(committed.length, 1)
        compare(committed[0], "Old")

        label.beginEdit()
        compare(label.editing, true)
        label.cancelEdit()
        compare(label.editing, false)
        compare(canceled.length, 1)
        compare(label.text, "Old")

        // Committing without an edit in progress is a no-op.
        label.commitEdit()
        compare(committed.length, 1)

        label.editable = false
        label.beginEdit()
        compare(label.editing, false)
    }

    function test_filterPillBarKeepsOneSelectionWhenExclusive() {
        const bar = pillBarComponent.createObject(host, { items: ["All", "Music", "Video"] })

        compare(bar.itemId("Music", 1), 1)
        compare(bar.itemId({ id: "music" }, 1), "music")
        compare(bar.isSelected(1), false)

        const changes = []
        bar.selectionChanged.connect(function(ids) { changes.push(ids.slice()) })

        bar.choose(1, true)
        compare(bar.selectedId, 1)
        compare(bar.selectedIds.length, 1)
        compare(bar.selectedIds[0], 1)
        compare(bar.isSelected(1), true)
        compare(changes.length, 1)

        bar.choose(2, true)
        compare(bar.selectedId, 2)
        compare(bar.isSelected(1), false)
        compare(bar.isSelected(2), true)

        bar.choose(2, false)
        compare(bar.selectedId, -1)
        compare(bar.selectedIds.length, 0)
        compare(bar.isSelected(2), false)
    }

    function test_filterPillBarAccumulatesWhenNotExclusive() {
        const bar = pillBarComponent.createObject(host, {
            items: [{ id: "music" }, { id: "video" }],
            exclusive: false
        })

        bar.choose("music", true)
        bar.choose("video", true)
        bar.choose("video", true)
        compare(bar.selectedIds.length, 2)
        compare(bar.isSelected("music"), true)
        compare(bar.isSelected("video"), true)

        bar.choose("music", false)
        compare(bar.selectedIds.length, 1)
        compare(bar.isSelected("music"), false)
    }

    function test_undoToastRunsTheActionThenDismisses() {
        const toast = toastComponent.createObject(host)
        const undone = []
        const dismissed = []
        toast.undoRequested.connect(function() { undone.push(true) })
        toast.dismissed.connect(function() { dismissed.push(true) })

        let actionRan = false
        toast.undoAction = function() { actionRan = true }
        toast.undo()

        compare(undone.length, 1)
        compare(actionRan, true)
        compare(dismissed.length, 1)
        compare(toast.visible, false)

        toast.dismiss()
        compare(dismissed.length, 2)
    }
}
