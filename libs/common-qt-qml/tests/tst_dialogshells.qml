import QtQuick
import QtQuick.Window
import QtTest
import CommonUi

TestCase {
    id: testCase
    name: "CommonUiDialogShells"
    when: windowShown

    Component {
        id: hostComponent
        Window {
            width: 640
            height: 480
            visible: true
        }
    }

    Component { id: settingsComponent; SettingsDialog {} }
    Component { id: issuesComponent; IssuesDialog {} }
    Component { id: errorComponent; ErrorDetailsDialog {} }
    Component { id: unsavedComponent; UnsavedChangesDialog {} }
    SignalSpy { id: checkedIndicesSpy }

    Component {
        id: segmentedComponent
        SegmentedButtonGroup {
            Button { text: "One" }
            Button { text: "Two" }
            Button { text: "Three" }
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

    function test_settingsDialogGuardBlocksHandlersAndReportsItsReason() {
        const dialog = settingsComponent.createObject(host, {
            pages: [{ title: "General" }, { title: "Advanced" }]
        })
        const rejected = []
        const saved = []
        dialog.saveRejected.connect(function(reason) { rejected.push(reason) })
        dialog.settingsSaved.connect(function() { saved.push(true) })

        compare(dialog.titles().length, 2)
        compare(dialog.titles()[1], "Advanced")

        const order = []
        dialog.saveGuard = function() {
            order.push("guard")
            return false
        }
        dialog.saveHandlers = [function() {
            order.push("handler")
            return true
        }]

        compare(dialog.runSave(), false)
        compare(order.length, 1)
        compare(order[0], "guard")
        verify(dialog.saveError.length > 0)
        compare(rejected.length, 1)
        compare(rejected[0], dialog.saveError)
        compare(saved.length, 0)
    }

    function test_settingsDialogRunsHandlersInOrderAndOnlyThenSaves() {
        const dialog = settingsComponent.createObject(host, { pages: [] })
        const order = []
        const saved = []
        dialog.settingsSaved.connect(function() { saved.push(true) })
        dialog.saveGuard = function() { order.push("guard"); return true }
        dialog.saveHandlers = [
            function() { order.push("first"); return true },
            function() { order.push("second"); return false }
        ]

        compare(dialog.runSave(), false)
        compare(order.length, 3)
        compare(order[2], "second")
        verify(dialog.saveError.length > 0)
        compare(saved.length, 0)

        order.length = 0
        dialog.saveHandlers = [function() { order.push("only"); return true }]
        compare(dialog.saveNow(), true)
        compare(saved.length, 1)
        compare(dialog.saveError, "")
    }

    function test_issuesDialogTitlesSelectionAndFallbacks() {
        const dialog = issuesComponent.createObject(host, {
            issues: [
                { title: "Missing cover", severity: "error", details: "no artwork" },
                { summary: "Slow scan" }
            ]
        })

        compare(dialog.selectedIndex, 0)
        compare(dialog.selectedIssue.title, "Missing cover")
        compare(dialog.issueTitle(dialog.issues[1]), "Slow scan")
        compare(dialog.issueTitle({ message: "Raw message" }), "Raw message")
        compare(dialog.issueTitle(null), "")

        dialog.selectedIndex = 1
        compare(dialog.selectedIssue.summary, "Slow scan")
        dialog.selectedIndex = 5
        compare(dialog.selectedIssue, null)
    }

    function test_errorDetailsDialogResolvesFieldsAndFormatsResponses() {
        const dialog = errorComponent.createObject(host, {
            error: {
                status: 500,
                endpoint: "/api/tracks",
                code: "E_BACKEND",
                message: "boom",
                response: "{\"detail\":\"bad\"}"
            }
        })

        compare(dialog.value("status", "statusCode"), "500")
        compare(dialog.value("endpoint"), "/api/tracks")
        compare(dialog.value("missing"), "")

        // A JSON string is re-indented, an object is serialised, and anything
        // else that is not JSON survives verbatim.
        verify(dialog.responseText().indexOf("\"detail\": \"bad\"") >= 0)
        dialog.error = { body: { a: 1 } }
        verify(dialog.responseText().indexOf("\"a\": 1") >= 0)
        dialog.error = { response: "not json" }
        compare(dialog.responseText(), "not json")
        dialog.error = {}
        compare(dialog.responseText(), "")
    }

    function test_unsavedChangesDialogExposesEveryChoice() {
        const dialog = unsavedComponent.createObject(host, {
            description: "Close the document?",
            saveText: "Save it",
            discardText: "Throw it away",
            cancelText: "Stay"
        })
        const choices = []
        dialog.choiceMade.connect(function(choice) { choices.push(choice) })

        compare(dialog.description, "Close the document?")
        compare(dialog.saveText, "Save it")
        compare(dialog.discardText, "Throw it away")
        compare(dialog.cancelText, "Stay")
        dialog.choiceMade("discard")
        compare(choices.length, 1)
        compare(choices[0], "discard")
    }

    function test_segmentedGroupAssignsPositionsAndKeepsOneChecked() {
        const group = segmentedComponent.createObject(host, { checkedIndex: 1 })
        group.updateButtons()

        const buttons = group.buttons()
        compare(buttons.length, 3)
        compare(buttons[0].segmentPosition, 1)
        compare(buttons[1].segmentPosition, 2)
        compare(buttons[2].segmentPosition, 3)
        compare(buttons[0].checked, false)
        compare(buttons[1].checked, true)
        compare(group.checkedIndices.length, 1)
        compare(group.checkedIndices[0], 1)

        const clicked = []
        const selected = []
        group.buttonClicked.connect(function(index) { clicked.push(index) })
        group.selectionChanged.connect(function(index) { selected.push(index) })

        // A real click toggles the button before handleClick() sees it.
        buttons[2].checked = true
        group.handleClick(buttons[2])
        compare(clicked.length, 1)
        compare(clicked[0], 2)
        compare(selected.length, 1)
        compare(selected[0], 2)
        compare(group.checkedIndex, 2)
        compare(buttons[0].checked, false)
        compare(buttons[2].checked, true)

        // Clicking the selected segment clears the exclusive selection.
        buttons[2].checked = false
        group.handleClick(buttons[2])
        compare(group.checkedIndex, -1)
        compare(selected.length, 2)
        compare(selected[1], -1)
    }

    function test_segmentedGroupSupportsMultipleSelections() {
        const group = segmentedComponent.createObject(host, {
            exclusive: false,
            checkedIndices: [0, 2]
        })
        checkedIndicesSpy.target = group
        checkedIndicesSpy.signalName = "checkedIndicesChanged"
        checkedIndicesSpy.clear()

        // The group canonicalizes externally supplied indices once. Its
        // changed signal must not recursively assign fresh but equal arrays.
        group.checkedIndices = [2, 0, 2]
        compare(checkedIndicesSpy.count, 2)
        compare(group.checkedIndices.join(","), "0,2")

        group.updateButtons()
        group.syncCheckedState()

        const buttons = group.buttons()
        compare(buttons[0].checked, true)
        compare(buttons[1].checked, false)
        compare(buttons[2].checked, true)
        compare(group.checkedIndices.length, 2)
        compare(group.checkedIndices[1], 2)
    }
}
