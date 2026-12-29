import QtQuick
import QtTest
import "../contents/ui/PssUtils.js" as PssUtils

TestCase {
    name: "PssUtils"

    function row(overrides) {
        return Object.assign({
            name: "proc",
            application: "",
            executable: "",
            path: "/usr/bin/proc",
            pss: 1048576,
            uss: 524288,
            rss: 2097152,
            swap: 0
        }, overrides || {})
    }

    function snapshot(overrides) {
        return Object.assign({
            rows: [row()],
            swap_total: 0,
            swap_used: 0
        }, overrides || {})
    }

    function test_validateSnapshotRejectsMalformedShapes() {
        verify(PssUtils.validateSnapshot(null).length > 0)
        verify(PssUtils.validateSnapshot({}).length > 0)
        verify(PssUtils.validateSnapshot(snapshot({ rows: null })).length > 0)
        verify(PssUtils.validateSnapshot(snapshot({ rows: "not-a-list" })).length > 0)
        verify(PssUtils.validateSnapshot(snapshot({ swap_total: -1 })).length > 0)
        verify(PssUtils.validateSnapshot(snapshot({ swap_used: -1 })).length > 0)
        verify(PssUtils.validateSnapshot(snapshot({ swap_total: NaN })).length > 0)
        verify(PssUtils.validateSnapshot(snapshot({ swap_used: Infinity })).length > 0)
        verify(PssUtils.validateSnapshot(snapshot({ swap_total: "0" })).length > 0)
        compare(PssUtils.validateSnapshot(snapshot()), "")
    }

    function test_validateSnapshotChecksOptionalRamTotals() {
        compare(PssUtils.validateSnapshot(snapshot({ ram_total: 0, ram_used: 0 })), "")
        verify(PssUtils.validateSnapshot(snapshot({ ram_total: -1, ram_used: 0 })).length > 0)
        verify(PssUtils.validateSnapshot(snapshot({ ram_total: 0, ram_used: -1 })).length > 0)
        verify(PssUtils.validateSnapshot(snapshot({ ram_total: NaN, ram_used: 0 })).length > 0)
        verify(PssUtils.validateSnapshot(snapshot({ ram_total: "1", ram_used: 0 })).length > 0)
        // Both RAM fields must be present together or absent together.
        verify(PssUtils.validateSnapshot(snapshot({ ram_total: 1 })).length > 0)
        verify(PssUtils.validateSnapshot(snapshot({ ram_used: 1 })).length > 0)
    }

    function test_validateSnapshotRejectsMalformedAndNegativeRows() {
        verify(PssUtils.validateSnapshot(snapshot({ rows: [null] })).length > 0)
        verify(PssUtils.validateSnapshot(snapshot({ rows: [row({ name: 7 })] })).length > 0)
        verify(PssUtils.validateSnapshot(snapshot({ rows: [row({ application: null })] })).length > 0)
        verify(PssUtils.validateSnapshot(snapshot({ rows: [row({ executable: null })] })).length > 0)
        verify(PssUtils.validateSnapshot(snapshot({ rows: [row({ path: null })] })).length > 0)
        verify(PssUtils.validateSnapshot(snapshot({ rows: [row({ pss: -1 })] })).length > 0)
        verify(PssUtils.validateSnapshot(snapshot({ rows: [row({ uss: -1 })] })).length > 0)
        verify(PssUtils.validateSnapshot(snapshot({ rows: [row({ rss: -1 })] })).length > 0)
        verify(PssUtils.validateSnapshot(snapshot({ rows: [row({ swap: -1 })] })).length > 0)
        verify(PssUtils.validateSnapshot(snapshot({ rows: [row({ pss: NaN })] })).length > 0)
        verify(PssUtils.validateSnapshot(snapshot({ rows: [row({ rss: Infinity })] })).length > 0)
        verify(PssUtils.validateSnapshot(snapshot({ rows: [row({ uss: "1" })] })).length > 0)
        // Zero-valued columns are valid.
        compare(PssUtils.validateSnapshot(snapshot({ rows: [row({ pss: 0, uss: 0, rss: 0, swap: 0 })] })), "")
    }

    function test_displayNameAndMemoryFormatting() {
        compare(PssUtils.displayName(null), "")
        compare(PssUtils.displayName({ name: "firefox" }), "firefox")
        compare(PssUtils.displayName({
            name: "firefox",
            application: "firefox",
            executable: "firefox"
        }), "firefox")
        compare(PssUtils.displayName({
            name: "firefox",
            application: "firefox",
            executable: "firefox-bin"
        }), "firefox (firefox-bin)")
        compare(PssUtils.displayName({
            name: "fallback",
            application: "firefox",
            executable: ""
        }), "fallback")

        compare(PssUtils.memory(0), "0")
        compare(PssUtils.memory(1048576), "1.00")
        compare(PssUtils.memory(1536), "0.00")
        compare(PssUtils.memory(-1), "0")
        compare(PssUtils.memory(NaN), "0")
        compare(PssUtils.memory(Infinity), "0")
        compare(PssUtils.memory(undefined), "0")
    }

    function test_usedRamAndSwapPercentClampBadValues() {
        compare(PssUtils.usedRamText(0, 100), "\u2014")
        compare(PssUtils.usedRamText(-1, 100), "\u2014")
        compare(PssUtils.usedRamText(NaN, 100), "\u2014")
        compare(PssUtils.usedRamText(1048576, 524288), "0.5 GB")
        compare(PssUtils.usedRamText(1048576, -10), "0.0 GB")

        compare(PssUtils.swapPercent(0, 10), 0)
        compare(PssUtils.swapPercent(-1, 10), 0)
        compare(PssUtils.swapPercent(NaN, 10), 0)
        compare(PssUtils.swapPercent(100, 50), 50)
        compare(PssUtils.swapPercent(100, 150), 100)
        compare(PssUtils.swapPercent(100, -10), 0)
        compare(PssUtils.swapPercent(3, 1), 33)
        compare(PssUtils.swapPercent(100, Infinity), 0)
    }

    function test_totalPssAndFilterRowsHandleListEdges() {
        compare(PssUtils.totalPss(null), 0)
        compare(PssUtils.totalPss("not-a-list"), 0)
        compare(PssUtils.totalPss([
            { pss: 1048576 },
            null,
            { pss: undefined },
            { pss: 1048576 }
        ]), 2097152)

        const rows = [
            row({ name: "firefox", application: "firefox", executable: "firefox-bin" }),
            row({ name: "kwin" })
        ]
        compare(PssUtils.filterRows(null, "fire").length, 0)
        compare(PssUtils.filterRows(rows, "").length, 2)
        compare(PssUtils.filterRows(rows, "   ").length, 2)
        compare(PssUtils.filterRows(rows, "BIN").length, 1)
        compare(PssUtils.filterRows(rows, "bin")[0].name, "firefox")
        compare(PssUtils.filterRows(rows, "missing").length, 0)
    }

    function test_valueColumnSampleAndSnapshotText() {
        compare(PssUtils.valueColumnSample([]), "0.00")
        compare(PssUtils.valueColumnSample([row({ pss: 1048576 })]), "0.00")
        compare(PssUtils.valueColumnSample([row({ pss: 10485760 })]), "00.00")
        compare(PssUtils.valueColumnSample([row({ pss: NaN, uss: 1048576 })]), "0.00")

        compare(PssUtils.snapshotText([]), "")
        compare(PssUtils.snapshotText(null), "")
        compare(PssUtils.snapshotText([
            row({
                name: "firefox",
                application: "firefox",
                executable: "firefox-bin",
                uss: 524288,
                pss: 1048576,
                rss: 2097152,
                swap: 0
            })
        ]), "firefox (firefox-bin)\t0.50\t1.00\t2.00\t0")
    }
}
