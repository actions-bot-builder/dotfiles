import QtQuick
import QtTest

TestCase {
    id: testCase
    name: "CommonUiDialogButtonBox"

    function create() {
        const component = Qt.createComponent(Qt.resolvedUrl("../CommonUi/DialogButtonBox.qml"))
        if (component.status === Component.Loading)
            tryVerify(() => component.status !== Component.Loading, 3000)
        verify(component.status === Component.Ready, component.errorString())
        const box = component.createObject(testCase, { width: 520, height: 40 })
        verify(box !== null)
        return box
    }

    function roleButton(box, role) {
        const button = findChild(box, "dialogButtonBox_" + role)
        verify(button !== null, "missing " + role + " action button")
        return button
    }

    function test_acceptCancelApplyEmitTheirMatchingSignals() {
        const box = create()
        const accept = roleButton(box, "accept")
        const cancel = roleButton(box, "cancel")
        const apply = roleButton(box, "apply")
        compare(accept.text, "OK")
        compare(cancel.text, "Cancel")
        compare(apply.text, "Apply")
        tryVerify(() => accept.x < cancel.x && cancel.x < apply.x)

        let accepted = 0
        let rejected = 0
        let applied = 0
        box.accepted.connect(() => accepted += 1)
        box.rejected.connect(() => rejected += 1)
        box.applied.connect(() => applied += 1)

        accept.click()
        cancel.click()
        apply.click()
        compare(accepted, 1)
        compare(rejected, 1)
        compare(applied, 1)
        box.destroy()
    }

    function test_visibilityTextEnabledStateAndOrientationAreConfigurable() {
        const box = create()
        const accept = roleButton(box, "accept")
        const cancel = roleButton(box, "cancel")
        const apply = roleButton(box, "apply")

        box.acceptText = "Save"
        box.cancelText = "Discard"
        box.applyText = "Apply now"
        box.applyButtonEnabled = false
        box.cancelButtonVisible = false
        wait(0)
        compare(accept.text, "Save")
        compare(cancel.text, "Discard")
        compare(apply.text, "Apply now")
        verify(!apply.enabled)
        verify(!cancel.visible)

        box.orientation = Qt.Vertical
        compare(box.orientation, Qt.Vertical)
        compare(findChild(box, "dialogButtonBoxFlow").flow, Flow.TopToBottom)
        box.destroy()
    }
}
