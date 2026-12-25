pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Window
import QtTest

import CommonUi

// The shared pointer affordances: a clickable element must show the pointing
// hand, and a label that acts like a link must also change its ink. Both used to
// be hand-rolled in every page, and the hand was the part that got forgotten.
TestCase {
    id: testCase
    name: "ClickableAffordances"
    when: windowShown

    Component {
        id: windowComponent
        Window {
            width: 320
            height: 240
            visible: true
        }
    }

    Component {
        id: signalSpyComponent
        SignalSpy { signalName: "clicked" }
    }

    Component {
        id: linkComponent
        ClickableText {
            x: 20
            y: 20
            text: "Open folder"
            font.pixelSize: 13
        }
    }

    Component {
        id: inertLinkComponent
        ClickableText {
            x: 20
            y: 20
            text: "Not a link"
            interactive: false
        }
    }

    Component {
        id: areaComponent
        Rectangle {
            x: 20
            y: 20
            width: 120
            height: 40
            color: Theme.surface

            ClickableArea {
                anchors.fill: parent
            }
        }
    }

    Component {
        id: rowComponent
        ListRow {
            x: 20
            y: 20
            width: 200

            Text {
                anchors.centerIn: parent
                text: "Latest files"
                color: Theme.muted
            }
        }
    }

    function test_clickableTextChangesInkAndShowsHand() {
        const host = createTemporaryObject(windowComponent, testCase)
        verify(host)
        const link = createTemporaryObject(linkComponent, host.contentItem)
        verify(link)
        const hover = findChild(link, "clickableTextHover")
        verify(hover)
        const spy = createTemporaryObject(signalSpyComponent, host, { target: link })
        verify(spy && spy.valid)

        compare(link.color, Theme.text)

        mouseMove(link, 5, 5)
        tryCompare(hover, "hovered", true)
        compare(hover.cursorShape, Qt.PointingHandCursor)
        compare(link.color, Theme.accentText)

        mouseClick(link, 5, 5)
        compare(spy.count, 1)

        // Leaving the label restores the body ink, so an active link is the only
        // text that reads as a link.
        mouseMove(host.contentItem, 250, 200)
        tryCompare(hover, "hovered", false)
        compare(link.color, Theme.text)
    }

    function test_nonInteractiveTextIsNotALink() {
        const host = createTemporaryObject(windowComponent, testCase)
        verify(host)
        const label = createTemporaryObject(inertLinkComponent, host.contentItem)
        verify(label)
        const hover = findChild(label, "clickableTextHover")
        verify(hover)
        const spy = createTemporaryObject(signalSpyComponent, host, { target: label })
        verify(spy && spy.valid)

        mouseMove(label, 5, 5)
        tryCompare(hover, "hovered", false)
        compare(hover.cursorShape, Qt.PointingHandCursor)
        compare(label.color, Theme.text)
        mouseClick(label, 5, 5)
        compare(spy.count, 0)
    }

    function test_clickableAreaShowsHandAndEmitsClicked() {
        const host = createTemporaryObject(windowComponent, testCase)
        verify(host)
        const area = createTemporaryObject(areaComponent, host.contentItem)
        verify(area)
        const hover = findChild(area, "clickableAreaHover")
        const overlay = findChild(area, "clickableArea")
        verify(hover && overlay)
        const spy = createTemporaryObject(signalSpyComponent, area, { target: overlay })
        verify(spy && spy.valid)

        mouseMove(area, 60, 20)
        tryCompare(hover, "hovered", true)
        compare(hover.cursorShape, Qt.PointingHandCursor)
        compare(overlay.hovered, true)

        mouseClick(area, 60, 20)
        compare(spy.count, 1)

        // The host reads `hovered` for its own hover state (a tooltip, say), so
        // leaving the area has to clear it.
        mouseMove(host.contentItem, 300, 220)
        tryCompare(hover, "hovered", false)
        compare(overlay.hovered, false)
    }

    function test_listRowLiftsOnHoverAndEmitsClicked() {
        const host = createTemporaryObject(windowComponent, testCase)
        verify(host)
        const row = createTemporaryObject(rowComponent, host.contentItem)
        verify(row)
        const hover = findChild(row, "listRowHover")
        verify(hover)
        const spy = createTemporaryObject(signalSpyComponent, host, { target: row })
        verify(spy && spy.valid)

        compare(row.color, row.baseColor)

        mouseMove(row, 10, 10)
        tryCompare(hover, "hovered", true)
        compare(hover.cursorShape, Qt.PointingHandCursor)
        compare(row.color, Theme.controlListRowHover)

        mouseClick(row, 10, 10)
        compare(spy.count, 1)
    }

    function test_inertListRowTakesNoPointer() {
        const host = createTemporaryObject(windowComponent, testCase)
        verify(host)
        const row = createTemporaryObject(rowComponent, host.contentItem,
                                          { interactive: false })
        verify(row)
        const hover = findChild(row, "listRowHover")
        verify(hover)
        const spy = createTemporaryObject(signalSpyComponent, host, { target: row })
        verify(spy && spy.valid)

        mouseMove(row, 10, 10)
        tryCompare(hover, "hovered", false)
        compare(row.color, row.baseColor)
        mouseClick(row, 10, 10)
        compare(spy.count, 0)
    }
}
