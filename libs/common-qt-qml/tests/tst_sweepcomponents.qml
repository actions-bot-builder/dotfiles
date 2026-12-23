import QtQuick
import QtQuick.Window
import QtTest
import CommonUi

// Behavioural coverage for components that used to be covered only by the
// "every registered type instantiates" sweep in tst_commonui.qml.
TestCase {
    id: testCase
    name: "CommonUiSweepComponents"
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
        id: emptyComponent
        EmptyState {
            title: "Nothing here"
            message: "Add a file to get started"
            actionText: "Add"
        }
    }

    Component {
        id: formFieldComponent
        FormField {
            label: "Name"
            hint: "Shown in the library"
            TextField { placeholderText: "Artist" }
        }
    }

    Component {
        id: feedbackComponent
        FeedbackButton {
            text: "Save"
            variant: "primary"
        }
    }

    Component {
        id: swatchComponent
        ColorSwatchButton {
            colorValue: "#000000"
        }
    }

    Component {
        id: messageComponent
        MessageDialog {
            message: "Delete this track?"
            confirmation: true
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

    function buttonWithText(root, text) {
        const items = descendants(root, [])
        for (let i = 0; i < items.length; ++i) {
            if (items[i].text === text && items[i].variant !== undefined)
                return items[i]
        }
        return null
    }

    function test_emptyStateShowsItsTextAndTriggersTheAction() {
        const state = emptyComponent.createObject(host)
        const triggered = []
        state.actionTriggered.connect(function() { triggered.push(true) })

        compare(state.title, "Nothing here")
        compare(state.message, "Add a file to get started")
        verify(state.implicitHeight > 0)

        const action = buttonWithText(state, "Add")
        verify(action !== null)
        tryVerify(() => action.width > 0)
        mouseClick(action)
        compare(triggered.length, 1)
    }

    function test_formFieldHostsItsControlAndReflowsWithoutALabel() {
        const field = formFieldComponent.createObject(host)
        const items = descendants(field, [])
        let input = null
        for (let i = 0; i < items.length; ++i) {
            if (items[i].placeholderText === "Artist")
                input = items[i]
        }
        verify(input !== null)
        compare(field.label, "Name")
        compare(field.hint, "Shown in the library")

        const withLabel = field.implicitHeight
        verify(withLabel > 0)
        field.label = ""
        verify(field.implicitHeight < withLabel)
        field.hint = ""
        field.label = "Name"
        verify(field.implicitHeight < withLabel)
    }

    function test_feedbackButtonRestoresItsIdleState() {
        const button = feedbackComponent.createObject(host)
        compare(button.text, "Save")
        compare(button.variant, "primary")

        button.showFeedback("Saved", -1)
        compare(button.showingFeedback, true)
        compare(button.text, "Saved")
        // No feedbackVariant means the idle variant stays visible.
        compare(button.variant, "primary")

        button.reset()
        compare(button.showingFeedback, false)
        compare(button.text, "Save")
        compare(button.variant, "primary")

        // A caller edit while idle becomes the new idle label.
        button.text = "Store"
        button.showFeedback("Stored", -1)
        button.reset()
        compare(button.text, "Store")

        // timeout 0 keeps the feedback until reset() is called.
        button.showFeedback("Working", 0)
        wait(80)
        compare(button.showingFeedback, true)
        button.reset()
        compare(button.text, "Store")
    }

    function test_colorSwatchShowsTheColourAndAsksTheHostToPick() {
        const swatch = swatchComponent.createObject(host)
        compare(swatch.text, "#000000")
        verify(swatch.inkColor === Theme.text || swatch.inkColor === Theme.textOnAccent)

        const requested = []
        swatch.colorRequested.connect(function() { requested.push(true) })
        mouseClick(swatch)
        compare(requested.length, 1)

        swatch.colorValue = "#FF8800"
        compare(swatch.text, "#FF8800")
        swatch.showValue = false
        compare(swatch.text, "")
        compare(swatch.implicitWidth, 36)
    }

    function test_confirmationDialogOnlyConfirmsWhenConfirming() {
        const dialog = messageComponent.createObject(host)
        dialog.open()
        tryVerify(() => dialog.visible)
        const confirmed = []
        dialog.confirmed.connect(function() { confirmed.push(true) })

        const cancel = buttonWithText(dialog.footer, "Cancel")
        verify(cancel !== null)
        compare(cancel.visible, true)

        dialog.confirmation = false
        compare(cancel.visible, false)
        dialog.accept()
        compare(confirmed.length, 0)

        dialog.confirmation = true
        dialog.accept()
        compare(confirmed.length, 1)
        dialog.close()
    }
}
