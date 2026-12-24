import QtQuick
import QtQuick.Window
import QtTest

import "../contents/ui" as Bottleneck
import "../contents/ui/BottleneckUtils.js" as ChurnUtils

TestCase {
    id: testCase
    name: "BottleneckChurn"
    when: windowShown

    Window {
        id: hostWindow
        width: 360
        height: 240
        visible: true
    }

    Component {
        id: churnCardComponent
        Bottleneck.BottleneckChurnCard {
            width: 320
            height: 200
        }
    }

    function sampleDocument() {
        return {
            entries: [
                {
                    label: "Chrome",
                    mb_per_min: 1536,
                    written_bytes: 2 * 1024 * 1024 * 1024,
                    span_secs: 60,
                    detected_at_ms: 60000,
                    units: ["app-chrome.scope"],
                    mounts: ["/"]
                },
                null,
                { label: "" },
                {
                    label: "docker 0123456789ab",
                    mb_per_min: 512,
                    written_bytes: 512 * 1024 * 1024,
                    span_secs: 30,
                    detected_at_ms: 30000
                }
            ]
        }
    }

    function test_parsesTheRustDiskChurnSchema() {
        const entries = ChurnUtils.churnEntriesFrom(sampleDocument())

        compare(entries.length, 2)
        compare(entries[0].label, "Chrome")
        compare(entries[0].rate, 1536)
        compare(entries[0].written, 2 * 1024 * 1024 * 1024)
        compare(entries[0].span, 60)
        compare(entries[0].detectedAt, 60000)
        compare(entries[0].units.join(","), "app-chrome.scope")
        compare(entries[0].mounts.join(","), "/")
        compare(entries[1].label, "docker 0123456789ab")
        compare(entries[1].units.length, 0)
        compare(ChurnUtils.churnEntriesFrom(null).length, 0)
    }

    function test_formatsRateAgeBytesAndTooltip() {
        const entries = ChurnUtils.churnEntriesFrom(sampleDocument())
        compare(ChurnUtils.churnRateText(entries[0]), "1.5 GiB/min")
        compare(ChurnUtils.churnRateText(entries[1]), "512 MiB/min")
        compare(ChurnUtils.churnAgeText(0, 100000), "")
        compare(ChurnUtils.churnAgeText(60000, 80000), "just now")
        compare(ChurnUtils.churnAgeText(60000, 60000 + 5 * 60000), "5 min ago")
        compare(ChurnUtils.churnAgeText(60000, 60000 + 2 * 3600000), "2 h ago")
        compare(ChurnUtils.churnAgeText(60000, 60000 + 3 * 86400000), "3 d ago")
        compare(ChurnUtils.humanBytes(512), "512 B")
        compare(ChurnUtils.humanBytes(1536), "1.5 KiB")
        const tooltip = ChurnUtils.churnTooltip(entries[0])
        verify(tooltip.indexOf("2.0 GiB written over 60 s") === 0)
        verify(tooltip.indexOf("Units: app-chrome.scope") !== -1)
        verify(tooltip.indexOf("Mounts: /") !== -1)
    }

    function test_cardRendersDiskChurnListItems() {
        const entries = ChurnUtils.churnEntriesFrom(sampleDocument())
        const card = createTemporaryObject(churnCardComponent, hostWindow.contentItem,
                                           { entries: entries })
        verify(card)
        tryCompare(card, "visible", true)

        const list = findChild(card, "churnList")
        verify(list)
        compare(list.count, 2)
        tryVerify(function() { return list.itemAtIndex(0) !== null })
        const row = list.itemAtIndex(0)
        verify(row)
        compare(findChild(row, "churnLabel").text, "Chrome")
        compare(findChild(row, "churnRate").text, "1.5 GiB/min")
        compare(findChild(card, "churnCount").text, "2")
    }

    function test_emptyChurnCardStaysHidden() {
        const card = createTemporaryObject(churnCardComponent, hostWindow.contentItem,
                                           { entries: [] })
        verify(card)
        compare(card.visible, false)
        const list = findChild(card, "churnList")
        verify(list)
        compare(list.count, 0)
    }
}
