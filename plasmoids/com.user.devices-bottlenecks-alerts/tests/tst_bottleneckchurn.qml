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

    QtObject {
        id: oldSdkSource
        property string source: "disk-churn"
    }

    QtObject {
        id: currentSdkSource
        property string source: "disk-churn"
        property bool requireHeartbeat: true
        property bool allowSharedDirectory: false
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

    function test_configureDiskChurnSourceGuardsOlderSdkObjects() {
        // Older commonui-sdk WatcherDataSource objects lack the two optional
        // properties. The helper must leave them untouched and not throw.
        compare("requireHeartbeat" in oldSdkSource, false)
        compare("allowSharedDirectory" in oldSdkSource, false)
        compare(ChurnUtils.configureDiskChurnSource(oldSdkSource), true)
        compare(oldSdkSource.source, "disk-churn")
        compare("requireHeartbeat" in oldSdkSource, false)
        compare("allowSharedDirectory" in oldSdkSource, false)

        compare(ChurnUtils.configureDiskChurnSource(currentSdkSource), true)
        compare(currentSdkSource.requireHeartbeat, false)
        compare(currentSdkSource.allowSharedDirectory, true)
        compare(currentSdkSource.source, "disk-churn")

        const plain = { source: "disk-churn" }
        compare(ChurnUtils.configureDiskChurnSource(plain), true)
        compare(Object.keys(plain).join(","), "source")

        compare(ChurnUtils.configureDiskChurnSource(null), false)
        compare(ChurnUtils.configureDiskChurnSource(undefined), false)
        compare(ChurnUtils.configureDiskChurnSource("not-an-object"), false)
    }

    function test_churnFormattingHandlesInvalidValues() {
        compare(ChurnUtils.churnRateText(null), "0 MiB/min")
        compare(ChurnUtils.churnRateText({ rate: -5 }), "0 MiB/min")
        compare(ChurnUtils.churnRateText({ rate: NaN }), "0 MiB/min")
        compare(ChurnUtils.churnRateText({ rate: Infinity }), "0 MiB/min")
        compare(ChurnUtils.churnRateText({ rate: "2048" }), "2.0 GiB/min")

        compare(ChurnUtils.churnAgeText(NaN, 1000), "")
        compare(ChurnUtils.churnAgeText(Infinity, 1000), "")
        compare(ChurnUtils.churnAgeText(60000, NaN), "")
        // Future timestamps clamp to just now instead of negative ages.
        compare(ChurnUtils.churnAgeText(120000, 60000), "just now")

        compare(ChurnUtils.humanBytes(-1), "0 B")
        compare(ChurnUtils.humanBytes(NaN), "0 B")
        compare(ChurnUtils.humanBytes(Infinity), "0 B")
        compare(ChurnUtils.humanBytes(undefined), "0 B")

        const tooltip = ChurnUtils.churnTooltip({
            written: NaN,
            span: -5,
            units: "not-a-list",
            mounts: null
        })
        compare(tooltip, "0 B written over 0 s")
        compare(ChurnUtils.churnTooltip(null), "0 B written over 0 s")
    }
}
