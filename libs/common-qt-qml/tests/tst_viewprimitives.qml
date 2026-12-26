import QtQuick
import QtQuick.Window
import QtTest
import CommonUi

TestCase {
    id: testCase
    name: "CommonUiViewPrimitives"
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
        id: headerComponent
        Header {
            width: 240
            title: "Library"
        }
    }

    Component {
        id: footerComponent
        FooterPanel {
            width: 320
            Text { text: "left" }
        }
    }

    Component {
        id: rightTextComponent
        Text { text: "right" }
    }

    Component {
        id: groupComponent
        GroupBox {
            width: 240
            title: "Options"
            checkable: true
            Text { text: "content" }
        }
    }

    Component {
        id: meterComponent
        MeterBar {
            width: 180
        }
    }

    Component {
        id: progressComponent
        ProgressBar {
            width: 200
            from: 0
            to: 100
            value: 50
        }
    }

    Component {
        id: listItemComponent
        ListItem {
            width: 300
            title: "Song"
            subtitle: "Artist"
            tag: "FLAC"
        }
    }

    Component {
        id: listRowComponent
        ListRow {
            width: 200
            Text { anchors.centerIn: parent; text: "row" }
        }
    }

    Component {
        id: tableHeaderComponent
        TableHeader {
            width: 240
            Text { anchors.centerIn: parent; text: "Title" }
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

    function create(source) {
        const object = Qt.createQmlObject(source, testCase, "tst_viewprimitives")
        verify(object !== null, "did not instantiate: " + source)
        return object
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

    function textItem(root, value) {
        const items = descendants(root, [])
        for (let i = 0; i < items.length; ++i) {
            if (items[i].text === value)
                return items[i]
        }
        return null
    }

    function test_headerDrawsItsTitleAndTogglesTheIcon() {
        const header = headerComponent.createObject(host)
        const title = textItem(header, "Library")
        verify(title !== null)
        compare(title.font.pixelSize, Theme.titleFontSize)
        compare(title.font.weight, Font.DemiBold)
        compare(title.color.toString(), Theme.text.toString())

        let icon = null
        const items = descendants(header, [])
        for (let i = 0; i < items.length; ++i) {
            if (items[i].source !== undefined)
                icon = items[i]
        }
        verify(icon !== null)
        compare(icon.visible, false)

        header.iconSource = Qt.resolvedUrl("../CommonUi/icons/disk.svg")
        compare(icon.visible, true)
        header.destroy()
    }

    function test_footerHostsBothGroupsAndItsDividers() {
        const footer = footerComponent.createObject(host)
        const left = textItem(footer, "left")
        verify(left !== null)
        verify(left.parent !== footer)

        const right = rightTextComponent.createObject(footer)
        footer.rightContent = right
        tryVerify(() => right.parent !== footer)
        compare(footer.rightContent, right)

        compare(footer.leftDividerVisible, false)
        compare(footer.rightDividerVisible, false)
        footer.addLeftDivider()
        compare(footer.leftDividerVisible, true)
        footer.addRightDivider()
        compare(footer.rightDividerVisible, true)
        footer.destroy()
    }

    function test_groupBoxTogglesItsContentFromTheTitle() {
        const group = groupComponent.createObject(host)
        compare(group.contentEnabled, true)
        compare(group.contentItem.enabled, true)

        tryVerify(() => group.label.width > 0)
        mouseClick(group.label, group.label.width / 2, group.label.height / 2)
        compare(group.checked, false)
        compare(group.contentEnabled, false)
        tryVerify(() => group.contentItem.enabled === false)

        mouseClick(group.label, group.label.width / 2, group.label.height / 2)
        compare(group.checked, true)
        tryVerify(() => group.contentItem.enabled === true)
        group.destroy()
    }

    function test_meterBarClampsFormatsAndSizesItsCaption() {
        const meter = meterComponent.createObject(host)
        meter.value = 1.5
        compare(meter.fraction, 1)
        meter.value = -1
        compare(meter.fraction, 0)
        meter.value = 0.756
        compare(meter.formatValue(0.756), "76%")
        meter.valueFormat = "fraction"
        compare(meter.formatValue(0.756), "0.76")
        meter.valueFormat = "integer"
        compare(meter.formatValue(0.756), "1")

        meter.valueFormat = "percent"
        meter.showValue = true
        compare(meter.displayCaption, "76%")
        meter.caption = "CPU"
        compare(meter.displayCaption, "CPU")

        const withoutCaption = meter.implicitHeight
        meter.caption = ""
        meter.showValue = false
        compare(meter.displayCaption, "")
        compare(meter.implicitHeight, Theme.contractMeterHeightPx)
        verify(withoutCaption > Theme.contractMeterHeightPx)

        const track = findChild(meter, "meterBarTrack")
        verify(track)
        compare(track.height, Theme.contractMeterHeightPx)
        meter.barHeight = Theme.space4
        compare(meter.implicitHeight, Theme.space4)
        compare(track.height, Theme.space4)
        meter.destroy()
    }

    function test_scoreBadgeUsesTheSharedBandsAtTheirBoundaries() {
        const unrated = create("import CommonUi\nScoreBadge { score: 0; text: '0' }")
        compare(unrated.fillColor.toString(), Theme.elevated.toString())

        const low = create("import CommonUi\nScoreBadge { score: 2.4; text: '2.4' }")
        compare(low.fillColor.toString(), Theme.scoreLow.toString())
        verify(low.fillColor.toString() !== Theme.danger.toString())

        const lowBelowDecent = create("import CommonUi\nScoreBadge { score: 5.9; text: '5.9' }")
        compare(lowBelowDecent.fillColor.toString(), Theme.scoreLow.toString())

        const mid = create("import CommonUi\nScoreBadge { score: 6; text: '6' }")
        compare(mid.fillColor.toString(), Theme.scoreMid.toString())
        verify(mid.fillColor.toString() !== Theme.danger.toString())

        const midBelowGood = create("import CommonUi\nScoreBadge { score: 7.49; text: '7.49' }")
        compare(midBelowGood.fillColor.toString(), Theme.scoreMid.toString())

        const goodBoundary = create("import CommonUi\nScoreBadge { score: 7.5; text: '7.5' }")
        compare(goodBoundary.fillColor.toString(), Theme.scoreGood.toString())

        const goodBelowHigh = create("import CommonUi\nScoreBadge { score: 7.99; text: '7.99' }")
        compare(goodBelowHigh.fillColor.toString(), Theme.scoreGood.toString())

        const high = create("import CommonUi\nScoreBadge { score: 8; text: '8' }")
        compare(high.fillColor.toString(), Theme.scoreHigh.toString())

        const highBelowExcellent = create("import CommonUi\nScoreBadge { score: 8.99; text: '8.99' }")
        compare(highBelowExcellent.fillColor.toString(), Theme.scoreHigh.toString())

        const excellent = create("import CommonUi\nScoreBadge { score: 9; text: '9' }")
        compare(excellent.fillColor.toString(), Theme.scoreExcellent.toString())
        compare(excellent.inkColor.toString(), Theme.scoreExcellentInk.toString())

        const exceptional = create("import CommonUi\nScoreBadge { score: 10; text: '10' }")
        compare(exceptional.fillColor.toString(), Theme.scoreExceptional.toString())

        unrated.destroy()
        low.destroy()
        lowBelowDecent.destroy()
        mid.destroy()
        midBelowGood.destroy()
        goodBoundary.destroy()
        goodBelowHigh.destroy()
        high.destroy()
        highBelowExcellent.destroy()
        excellent.destroy()
        exceptional.destroy()
    }

    function test_tagBadgeKeepsItsOwnInkAndLeftAlignment() {
        const tag = create("import CommonUi\nTagBadge { text: 'rock'; fillColor: '#123456'; inkColor: '#abcdef' }")
        compare(tag.color.toString(), "#123456")
        const label = textItem(tag, "rock")
        verify(label !== null)
        compare(label.color.toString(), "#abcdef")
        compare(label.x, Tokens.badgeTagPaddingX)
        compare(tag.implicitWidth, label.implicitWidth + 2 * Tokens.badgeTagPaddingX)
        tag.destroy()
    }

    function test_badgeVariantsChooseTheFillAndTheInk() {
        const neutral = create("import CommonUi\nBadge { text: 'idle' }")
        compare(neutral.color.toString(), Theme.raised.toString())
        const neutralLabel = textItem(neutral, "idle")
        verify(neutralLabel !== null)
        compare(neutralLabel.color.toString(), Theme.text.toString())
        compare(neutralLabel.font.capitalization, Font.AllUppercase)

        const success = create("import CommonUi\nBadge { text: 'ok'; variant: 'success' }")
        compare(success.color.toString(), Theme.success.toString())
        compare(textItem(success, "ok").color.toString(), Theme.textOnAccent.toString())

        const warning = create("import CommonUi\nBadge { text: 'warn'; variant: 'warning' }")
        compare(warning.color.toString(), Theme.warning.toString())

        const danger = create("import CommonUi\nBadge { text: 'bad'; variant: 'danger' }")
        compare(danger.color.toString(), Theme.danger.toString())

        neutral.destroy()
        success.destroy()
        warning.destroy()
        danger.destroy()
    }

    function test_progressBarSwitchesBetweenDeterminateAndIndeterminate() {
        const bar = progressComponent.createObject(host)
        compare(bar.visualPosition, 0.5)
        const fill = bar.contentItem.children[0]
        const chunk = bar.contentItem.children[1]
        compare(fill.visible, true)
        compare(chunk.visible, false)
        tryVerify(() => Math.abs(fill.width - 100) < 1)

        bar.indeterminate = true
        compare(fill.visible, false)
        compare(chunk.visible, true)
        compare(chunk.width, bar.width * 0.3)
        bar.destroy()
    }

    function test_listItemReflectsSelectionAndOptionalRows() {
        const row = listItemComponent.createObject(host)
        compare(row.color.toString(), Theme.surface.toString())
        verify(textItem(row, "Song") !== null)
        const subtitle = textItem(row, "Artist")
        verify(subtitle !== null)
        compare(subtitle.visible, true)

        let badge = null
        const items = descendants(row, [])
        for (let i = 0; i < items.length; ++i) {
            if (items[i].variant !== undefined && items[i].text === "FLAC")
                badge = items[i]
        }
        verify(badge !== null)
        compare(badge.visible, true)

        row.selected = true
        compare(row.color.toString(), Theme.selection.toString())
        compare(subtitle.color.toString(), Theme.text.toString())
        row.destroy()
    }

    function test_listRowHighlightsOnHoverAndClick() {
        const row = listRowComponent.createObject(host)
        verify(row !== null)
        tryVerify(() => host.active)

        // A compact row is transparent at rest, takes the neutral list-row hover
        // fill under the pointer, and its content sits inside the row surface.
        compare(row.color.toString(), "#00000000")
        verify(textItem(row, "row") !== null)
        verify(textItem(row, "row").parent !== row)

        mouseMove(row, 20, 10)
        tryCompare(row, "hovered", true)
        compare(row.color.toString(), Theme.controlListRowHover.toString())
        verify(row.color.toString() !== Theme.selection.toString())

        let clicks = 0
        row.clicked.connect(() => clicks += 1)
        mouseClick(row, 20, 10)
        compare(clicks, 1)

        row.selected = true
        compare(row.color.toString(), Theme.selection.toString())
        row.selected = false

        row.interactive = false
        mouseClick(row, 20, 10)
        compare(clicks, 1)
        row.destroy()
    }

    function test_tableHeaderUsesTheWidgetHeaderHeight() {
        const header = tableHeaderComponent.createObject(host)
        verify(header !== null)

        // applyTableStyle() fixes the C++ header at one label line plus 4px,
        // floored at 18px. The old fixed 28px left 6px above and below a 12px
        // label, which read as a table header with too much padding.
        compare(header.implicitHeight, Math.max(18, Math.ceil(header.labelHeight) + 4))
        verify(header.implicitHeight < 28)
        compare(header.height, header.implicitHeight)

        const label = textItem(header, "Title")
        verify(label !== null)
        verify(label.parent !== header)
        header.destroy()
    }
}
