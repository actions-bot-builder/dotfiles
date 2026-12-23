import QtQuick
import QtTest
import CommonUi

// Contracts for the newer composite controls that are not covered by the
// original CommonUi suite. Keep these tests on public state and signals so
// implementation changes can preserve behavior without freezing internals.
TestCase {
    id: testCase
    name: "CommonUiAdditional"

    function create(source) {
        const object = Qt.createQmlObject(source, testCase, "tst_additionalcomponents")
        verify(object !== null, "did not instantiate: " + source)
        return object
    }

    function findWithProperty(item, propertyName) {
        if (!item || item.children === undefined)
            return null
        for (let i = 0; i < item.children.length; ++i) {
            const child = item.children[i]
            if (child[propertyName] !== undefined)
                return child
            const nested = findWithProperty(child, propertyName)
            if (nested !== null)
                return nested
        }
        return null
    }

    function test_inlineLabelEditCommitsAndCancelsDrafts() {
        const label = create("import CommonUi\nInlineLabelEdit { text: 'Original'; width: 180 }")
        let committed = ""
        let canceledCount = 0
        label.committed.connect(value => committed = value)
        label.canceled.connect(() => canceledCount += 1)

        label.beginEdit()
        const field = findWithProperty(label, "placeholderText")
        verify(field !== null, "the inline editor should expose its TextField while editing")
        field.text = "Renamed"
        label.commitEdit()
        compare(label.text, "Renamed")
        compare(committed, "Renamed")
        verify(!label.editing)

        label.beginEdit()
        field.text = "Discard this"
        label.cancelEdit()
        compare(label.text, "Renamed")
        compare(canceledCount, 1)
        verify(!label.editing)
        label.destroy()
    }

    function test_historyCompleterFiltersDeduplicatesAndAccepts() {
        const host = create("import QtQuick\nimport CommonUi\nItem { width: 240; height: 40; "
                            + "TextField { id: field; text: 'al' } "
                            + "HistoryCompleter { id: history; target: field; "
                            + "entries: ['Alpha', 'Beta', 'Alpha', 'Alpine'] } "
                            + "property alias targetField: field; property alias history: history }")
        let activated = ""
        host.history.activated.connect(value => activated = value)
        host.history.refresh(true)
        compare(host.history.suggestions.length, 2)
        compare(host.history.suggestions[0], "Alpha")
        compare(host.history.suggestions[1], "Alpine")
        verify(host.history.completionsVisible)
        verify(host.history.accept(1))
        compare(host.targetField.text, "Alpine")
        compare(activated, "Alpine")
        verify(!host.history.completionsVisible)
        host.destroy()
    }

    function test_treeListExpansionAndChecksUpdateVisibleModel() {
        const tree = create("import CommonUi\nTreeList { width: 320; height: 160; "
                           + "nodes: [{ key: 'root', title: 'Root', children: "
                           + "[{ key: 'child', title: 'Child' }] }]; "
                           + "expandedKeys: ({ 'root': false }); checkboxesEnabled: true }")
        let expandedValue = null
        let checkedValue = null
        tree.expandedChanged.connect((key, node, expanded) => expandedValue = expanded)
        tree.checkedChanged.connect((key, node, checked) => checkedValue = checked)

        compare(tree.visibleNodes.length, 1)
        tree.toggleExpanded(tree.visibleNodes[0])
        compare(expandedValue, true)
        compare(tree.visibleNodes.length, 2)
        tree.toggleChecked(tree.visibleNodes[1], true)
        compare(checkedValue, true)
        compare(tree.checkedKeys.child, true)
        tree.destroy()
    }

    function test_fileTreeLoadsDirectoriesThroughInjectedProvider() {
        const tree = create("import CommonUi\nFileTree { width: 320; height: 180; "
                           + "rootPaths: ['/virtual']; checkboxesEnabled: true; "
                           + "directoryProvider: function(path) { "
                           + "if (path === '/virtual') return [{ path: '/virtual/folder', name: 'folder', isDirectory: true, isFile: false }]; "
                           + "return [{ path: '/virtual/folder/item.txt', name: 'item.txt', isDirectory: false, isFile: true }]; } }")
        compare(tree.treeNodes.length, 1)
        compare(tree.treeNodes[0].path, "/virtual")
        verify(tree.treeNodes[0].loaded)
        compare(tree.treeNodes[0].children.length, 1)
        tree.loadDirectory(tree.treeNodes[0].children[0])
        compare(tree.treeNodes[0].children[0].children[0].path, "/virtual/folder/item.txt")

        tree.setPathChecked("/virtual/folder", false)
        compare(tree.checkedPaths.indexOf("/virtual/folder"), -1)
        compare(tree.checkedPaths.indexOf("/virtual/folder/item.txt"), -1)
        tree.destroy()
    }

    function test_overlayPanelDismissesOnEscape() {
        const host = create("import QtQuick\nimport QtQuick.Window\nimport CommonUi\n"
                            + "Window { width: 500; height: 360; visible: true; "
                            + "OverlayPanel { id: overlay; anchors.fill: parent; headerText: 'Details' } "
                            + "property alias overlayPanel: overlay }")
        const overlay = host.overlayPanel
        verify(overlay !== null)
        let closedCount = 0
        overlay.closed.connect(() => closedCount += 1)
        wait(30)
        overlay.showOver()
        verify(overlay.visible)
        keyClick(Qt.Key_Escape)
        verify(!overlay.visible)
        compare(closedCount, 1)
        host.destroy()
    }

    function test_undoToastRunsActionAndDismisses() {
        const toast = create("import CommonUi\nUndoToast { timeoutMs: 0 }")
        let actionRan = false
        let undoRequested = 0
        let dismissed = 0
        toast.undoAction = function() { actionRan = true }
        toast.undoRequested.connect(() => undoRequested += 1)
        toast.dismissed.connect(() => dismissed += 1)

        toast.undo()
        verify(actionRan)
        compare(undoRequested, 1)
        compare(dismissed, 1)
        verify(!toast.visible)
        toast.destroy()
    }

    function test_heatmapTransposesCoordinatesAndEmitsCellSelection() {
        const host = create("import QtQuick.Window\nimport CommonUi\n"
                            + "Window { width: 240; height: 90; visible: true; "
                            + "HeatmapGrid { id: heatmap; anchors.fill: parent; "
                            + "rowHeaders: ['A', 'B']; columnHeaders: ['X', 'Y']; "
                            + "cells: [{ row: 0, col: 0, value: 0.25 }, "
                            + "{ row: 1, col: 0, value: 0.75 }] } "
                            + "property alias heatmap: heatmap }")
        const grid = host.heatmap
        wait(30)
        compare(grid.cellAt(0, 0).value, 0.25)
        grid.transposed = true
        compare(grid.cellAt(0, 1).value, 0.75)
        compare(grid.fillForValue(0).toString(), Theme.window.toString())
        compare(grid.fillForValue(1).toString(), Theme.accent.toString())

        let selectedRow = -1
        let selectedColumn = -1
        grid.cellClicked.connect((row, column, value) => {
            selectedRow = row
            selectedColumn = column
        })
        mouseClick(grid, grid.cellWidth + 8, grid.cellHeight + 8)
        compare(selectedRow, 0)
        compare(selectedColumn, 0)
        host.destroy()
    }

    function test_equalizerClampsBandsAndEmitsCompleteEffectState() {
        const equalizer = create("import CommonUi\nEqualizerPanel { width: 560; "
                                + "showTempo: false; showPitch: false; showDownload: false; "
                                + "presets: [{ name: 'Bass', gains: [6, 4, 2, 0, 0, 0, 0, 0, 0, 0], preampDb: -1 }] }")
        let effects = null
        equalizer.effectsChanged.connect(value => effects = value)
        equalizer.setGain(0, 99)
        compare(equalizer.gains[0], equalizer.maximumGain)
        verify(effects !== null)
        compare(effects.gains[0], equalizer.maximumGain)
        compare(effects.tempoPercent, equalizer.tempoPercent)

        equalizer.applyPreset(0)
        compare(equalizer.gains[0], 6)
        compare(equalizer.gains[1], 4)
        compare(equalizer.preampDb, -1)
        equalizer.destroy()
    }

    function test_resizableTextAreaClampsRequestedHeight() {
        const area = create("import CommonUi\nResizableTextArea { preferredHeight: 140; "
                           + "minimumHeight: 80; maximumHeight: 260 }")
        compare(area.clampHeight(10), 80)
        compare(area.clampHeight(180.4), 180)
        compare(area.clampHeight(500), 260)
        area.destroy()
    }
}
