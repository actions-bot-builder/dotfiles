import QtQuick
import QtQuick.Window
import QtTest
import CommonUi

TestCase {
    id: testCase
    name: "PopoverComponents"

    property var createdPopovers: []

    SignalSpy {
        id: effectValueSpy
        signalName: "valueEdited"
    }

    Window {
        id: hostWindow
        width: 320
        height: 240
        visible: false
        color: Theme.window

        Rectangle {
            id: anchor
            x: 270
            y: 205
            width: 40
            height: 20
            color: "transparent"
        }
    }

    function createPopover(fileName, properties) {
        const component = Qt.createComponent(Qt.resolvedUrl("../CommonUi/" + fileName),
                                             Component.PreferSynchronous)
        verify(component.status === Component.Ready,
               "%1 failed to load: %2".arg(fileName).arg(component.errorString()))
        const object = component.createObject(hostWindow, properties || {})
        verify(object !== null, "%1 failed to instantiate: %2".arg(fileName).arg(component.errorString()))
        createdPopovers.push(object)
        return object
    }

    function init() {
        hostWindow.width = 320
        hostWindow.height = 240
        hostWindow.visible = true
        wait(0)
    }

    function cleanup() {
        for (let index = 0; index < createdPopovers.length; ++index) {
            const popup = createdPopovers[index]
            popup.close()
            popup.destroy()
        }
        createdPopovers = []
        hostWindow.visible = false
    }

    function test_popoverCardFlipsAboveAndClampsToOverlay() {
        const card = createPopover("PopoverCard.qml", { width: 120, height: 60 })

        card.showBelow(anchor)
        tryVerify(() => card.opened)
        compare(card.x, 192)
        compare(card.y, 161)
        verify(card.x >= 0 && card.x + card.width <= hostWindow.width)
        verify(card.y >= 0 && card.y + card.height <= hostWindow.height)

        card.close()
        card.showAt(310, 230)
        tryVerify(() => card.opened)
        compare(card.x, 192)
        compare(card.y, 172)
    }

    function test_popoverCardIgnoresMissingAnchorAndAcceptsBorderRoleColor() {
        const card = createPopover("PopoverCard.qml", { width: 120, height: 60 })
        card.showBelow(null)
        verify(!card.opened)

        card.borderColor = Theme.warningBorder
        compare(card.borderColor, Theme.warningBorder)
    }

    function test_textPopoverSizesTextAndNotesAndKeepsThemInWindow() {
        hostWindow.width = 900
        hostWindow.height = 700
        wait(0)
        const popup = createPopover("TextPopover.qml")
        const notes = Array(80).fill("A note line with wrapped text to inspect.").join(" ")

        popup.showText(notes, 850, 650)
        tryVerify(() => popup.opened)
        compare(popup.text, notes)
        compare(popup.textLabel.text, notes)
        verify(popup.width > 280 && popup.width <= 620,
               "width %1, overlay %2, text %3".arg(popup.width).arg(popup.parent.width).arg(popup.text.length))
        verify(popup.height > 28)
        verify(popup.x >= popup.edgeMargin)
        verify(popup.x + popup.width <= hostWindow.width - popup.edgeMargin)
        verify(popup.y >= popup.edgeMargin)
        verify(popup.y + popup.height <= hostWindow.height - popup.edgeMargin)

        const nextNotes = "A short note shown through the notes entry point."
        popup.showNotes(nextNotes, 20, 20)
        compare(popup.text, nextNotes)
        compare(popup.textLabel.text, nextNotes)

        popup.showText("Short text uses the minimum card width.", 20, 20)
        compare(popup.width, 280)
        verify(popup.height >= 28)
    }

    function test_textPopoverScrollsLongContent() {
        hostWindow.width = 900
        hostWindow.height = 700
        wait(0)
        const popup = createPopover("TextPopover.qml")
        const longText = Array(1200).fill("Long notes remain readable in the scroll area.").join("\n")

        popup.showText(longText, 40, 40)
        tryVerify(() => popup.opened)
        verify(popup.textScroller.contentHeight > popup.textScroller.height,
               "long text should be clipped to the fitted viewport and remain scrollable")
        verify(popup.textScroller.contentWidth <= popup.textScroller.width)
    }

    function test_effectSliderFormatsSignedValuesAndClampsRange() {
        const popup = createPopover("EffectSliderPopover.qml", {
            minimum: -10,
            maximum: 10,
            signedValue: true
        })

        compare(popup.width, 180)
        compare(popup.height, 48)
        compare(popup.value, -10)
        compare(popup.valueLabel.text, "-10%")

        effectValueSpy.target = popup
        effectValueSpy.clear()
        popup.setValue(4)
        compare(popup.value, 4)
        compare(popup.valueLabel.text, "+4%")
        compare(effectValueSpy.count, 1)
        compare(effectValueSpy.signalArguments[0][0], 4)
        popup.setValue(0)
        compare(popup.valueLabel.text, "0%")
        popup.setValue(-3)
        compare(popup.valueLabel.text, "-3%")
        popup.setValue(50)
        compare(popup.value, 10)
        compare(popup.slider.value, 10)
        popup.setValue(-50)
        compare(popup.value, -10)
    }

    function test_effectSliderOmitsPlusForUnsignedPositiveValues() {
        const popup = createPopover("EffectSliderPopover.qml", {
            minimum: 0,
            maximum: 10,
            signedValue: false
        })

        popup.setValue(7)
        compare(popup.value, 7)
        compare(popup.valueLabel.text, "7%")
    }

    function test_effectSliderMovementUpdatesValueAndLabel() {
        const popup = createPopover("EffectSliderPopover.qml", {
            minimum: 0,
            maximum: 100,
            signedValue: true
        })
        popup.showAt(20, 20)
        tryVerify(() => popup.opened)

        mouseClick(popup.slider, popup.slider.width * 0.75, popup.slider.height / 2)
        tryVerify(() => popup.value >= 65 && popup.value <= 85)
        compare(popup.valueLabel.text, "+%1%".arg(popup.value))
    }
}
