import QtQuick
import QtTest
import CommonUi

TestCase {
    id: testCase
    name: "CommonUiTablePersistence"

    function createTable(source) {
        const table = Qt.createQmlObject("import CommonUi\n" + source,
                                         testCase, "tst_table_persistence")
        verify(table !== null, "did not instantiate Table: " + source)
        return table
    }

    function createStore() {
        const states = ({})
        let saves = 0
        let clears = 0
        return {
            seed: function(key, state) {
                states[key] = JSON.parse(JSON.stringify(state))
            },
            snapshot: function(key) {
                return states[key] ? JSON.parse(JSON.stringify(states[key])) : null
            },
            saveCount: function() { return saves },
            clearCount: function() { return clears },
            loadState: function(key) {
                return states[key] ? JSON.parse(JSON.stringify(states[key])) : ({})
            },
            saveState: function(key, state) {
                ++saves
                states[key] = JSON.parse(JSON.stringify(state))
                return true
            },
            clearState: function(key) {
                ++clears
                delete states[key]
                return true
            }
        }
    }

    function test_defaultsMatchColumnPersistenceContract() {
        const table = createTable("Table { width: 300; columns: [{ title: 'A' }, { title: 'B' }] }")
        compare(table.flexColumn, -1)
        compare(table.lastVisibleColumn, -2)
        compare(table.minimumFlexWidth, 60)
        compare(table.headerMenuEnabled, true)
        compare(table.saveDelayMs, 400)
        verify(!table.restoredFromState)
        compare(table.columnWidth(0), 150)
        compare(table.columnWidth(1), 150)
        table.destroy()
    }

    function test_defaultAndFixedWidthsPlusLastVisibleFlexColumn() {
        const table = createTable("Table { width: 400; columns: ["
                                 + "{ title: 'Identifier', width: 60 },"
                                 + "{ title: 'Description' },"
                                 + "{ accessibleText: 'Status column' }] }")
        table.setDefaultWidths({ "1": 100 })
        table.setFixedWidths({ "0": 80 })
        table.setFlexColumn(table.lastVisibleColumn)

        compare(table.flexColumn, -2)
        compare(table.columnWidth(0), 80)
        compare(table.columnWidth(1), 100)
        compare(table.columnWidth(2), 220)
        verify(table.isFixedColumn(0))
        table.setColumnWidth(0, 120)
        compare(table.columnWidths, [], "fixed column accepted a resize")
        table.setMinimumFlexWidth(260)
        compare(table.columnWidth(2), 260, "flex target did not honor its minimum width")
        table.setMinimumFlexWidth(60)

        table.setColumnVisible(2, false)
        compare(table.columnWidth(1), 320)
        table.setColumnVisible(0, false)
        compare(table.visibleColumnIndices, [1])
        table.setColumnVisible(1, false)
        compare(table.visibleColumnIndices, [1], "the final visible column was hidden")

        table.setColumnVisible(0, true)
        table.setFlexColumn(0)
        table.setMinimumFlexWidth(360)
        compare(table.minimumFlexWidth, 360)
        // Fixed widths take precedence over flex sizing.
        compare(table.columnWidth(0), 80)
        table.destroy()

        const declared = createTable("Table { width: 200; columns: ["
                                     + "{ title: 'Declared', width: 50 }, {}] }")
        compare(declared.columnWidth(0), 50)
        compare(declared.columnWidth(1), 150)
        declared.setDefaultWidths({ "0": 70 })
        compare(declared.columnWidth(0), 70)
        declared.destroy()
    }

    function test_labelsUseCustomThenAccessibleTooltipAndFallback() {
        const table = createTable("Table { columns: ["
                                 + "{ title: 'Display title' },"
                                 + "{ accessibleText: 'Accessible label' },"
                                 + "{ toolTip: 'Tooltip label' }, {}] }")
        table.setColumnLabel(0, "Override")
        compare(table.columnLabel(0), "Override")
        compare(table.columnLabel(1), "Accessible label")
        compare(table.columnLabel(2), "Tooltip label")
        compare(table.columnLabel(3), "Column 4")
        table.setColumnLabels({ "0": "Bulk label" })
        compare(table.columnLabel(0), "Bulk label")
        table.setColumnLabel(0, "")
        compare(table.columnLabel(0), "Display title")

        compare(table.headerMenuEnabled, true)
        table.setHeaderMenuEnabled(false)
        compare(table.headerMenuEnabled, false)
        table.destroy()
    }

    function test_savedColumnLayoutRestoresAndResetClearsWithoutResaving() {
        const store = createStore()
        store.seed("records", {
            order: [1, 0, 2],
            widths: [90, 160, 0],
            hidden: [2],
            sortColumn: 1,
            sortOrder: Qt.DescendingOrder
        })
        const table = createTable("Table { width: 400; columns: ["
                                 + "{ title: 'ID' }, { title: 'Name' }, { title: 'State' }] }")
        table.settingsStore = store
        table.persistenceKey = "records"

        verify(table.restoredFromState)
        compare(table.saveDelayMs, 400)
        compare(table.columnOrder, [1, 0, 2])
        compare(table.columnWidths, [90, 160, 0])
        compare(table.hiddenColumns, [2])
        compare(table.sortColumn, 1)
        compare(table.sortOrder, Qt.DescendingOrder)

        verify(table.clearState())
        compare(store.clearCount(), 1)
        compare(store.snapshot("records"), null)
        verify(!table.restoredFromState)
        compare(table.columnOrder, [0, 1, 2])
        compare(table.columnWidths, [])
        compare(table.hiddenColumns, [])
        compare(table.sortColumn, -1)
        table.destroy()
        compare(store.saveCount(), 0, "destruction recreated the cleared state")
    }

    function test_invalidRestoredStateIsRejectedWithoutHidingEveryColumn() {
        const store = createStore()
        store.seed("broken", {
            order: [0, 0],
            widths: [120, 160],
            hidden: [0, 1],
            sortColumn: 0,
            sortOrder: Qt.AscendingOrder
        })
        const table = createTable("Table { columns: [{ title: 'A' }, { title: 'B' }] }")
        table.settingsStore = store
        table.persistenceKey = "broken"

        verify(!table.restoredFromState)
        compare(table.hiddenColumns, [])
        compare(table.visibleColumnIndices, [0, 1])
        table.destroy()
    }

    function test_saveDelayAndExplicitSaveUseSettingsAdapter() {
        const store = createStore()
        const table = createTable("Table { columns: [{ title: 'One' }, { title: 'Two' }] }")
        table.settingsStore = store
        table.persistenceKey = "delayed"
        table.setSaveDelayMs(60)
        compare(table.saveDelayMs, 60)

        table.setColumnWidth(0, 120)
        wait(20)
        compare(store.saveCount(), 0, "layout was saved before the debounce interval")
        tryVerify(() => store.saveCount() === 1, 500)
        compare(store.snapshot("delayed").widths[0], 120)

        table.setColumnWidth(1, 140)
        verify(table.save())
        compare(store.saveCount(), 2, "save() did not flush pending layout immediately")
        compare(store.snapshot("delayed").widths[1], 140)

        table.setSaveDelayMs(0)
        table.setColumnWidth(0, 200)
        compare(store.saveCount(), 3, "zero delay did not persist synchronously")
        compare(store.snapshot("delayed").widths[0], 200)
        table.destroy()
    }
}
