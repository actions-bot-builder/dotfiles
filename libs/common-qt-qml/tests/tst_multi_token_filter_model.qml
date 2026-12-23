import QtQuick
import QtTest

TestCase {
    id: testCase
    name: "MultiTokenFilterModel"

    function createModel(properties) {
        const component = Qt.createComponent(
                    Qt.resolvedUrl("../CommonUi/MultiTokenFilterModel.qml"),
                    Component.PreferSynchronous)
        verify(component.status === Component.Ready, component.errorString())
        const model = component.createObject(testCase, properties || {})
        verify(model !== null, "MultiTokenFilterModel did not instantiate")
        return model
    }

    function test_defaultDisplayRoleRequiresEveryTokenAndReportsCounts() {
        const rows = [
            { display: "Aurora Ridge" },
            { display: "Aurora Lake" },
            { display: "Ridge Aurora" },
            { display: "Aurora" }
        ]
        const model = createModel({ sourceRows: rows, searchText: "aurora ridge" })

        compare(model.totalCount, 4)
        compare(model.matchedCount, 2)
        compare(model.filteredRows, [rows[0], rows[2]])
        compare(model.tokens, ["aurora", "ridge"])
        model.destroy()
    }

    function test_tokensCanMatchDifferentRolesAndUseQtCaseFolding() {
        const rows = [
            { title: "Long ſtory", artist: "Bee" },
            { title: "Long story", artist: "Bee" },
            { title: "Long story", artist: "Other" }
        ]
        const model = createModel({
            sourceRows: rows,
            searchRoles: ["title", "artist"],
            searchText: "LONG story bee"
        })

        compare(model.filteredRows, [rows[0], rows[1]])
        model.searchText = "long missing"
        compare(model.matchedCount, 0)
        model.destroy()
    }

    function test_emptyQueryKeepsRowsButEmptyRolesMatchNothing() {
        const rows = [{ title: "one" }, { title: "two" }]
        const model = createModel({ sourceRows: rows, searchRoles: ["title"] })

        compare(model.filteredRows, rows)
        model.searchRoles = []
        compare(model.matchedCount, 0)
        model.rowPredicate = function(rowIndex, row, tokens) {
            return tokens.length === 0 && rowIndex === 1 && row.title === "two"
        }
        compare(model.filteredRows, [rows[1]])
        model.destroy()
    }

    function test_sourceRowsSearchRolesAndSearchTextChangesRecomputeResults() {
        const model = createModel({
            sourceRows: [{ name: "Aurora" }, { label: "Borealis" }],
            searchRoles: ["name"],
            searchText: "aurora"
        })
        compare(model.matchedCount, 1)

        model.searchRoles = ["label"]
        compare(model.matchedCount, 0)
        model.searchText = "borealis"
        compare(model.filteredRows[0].label, "Borealis")

        const nextRows = [{ label: "Aurora" }, { label: "Borealis" }]
        model.sourceRows = nextRows
        compare(model.totalCount, 2)
        compare(model.filteredRows, [nextRows[1]])
        model.destroy()
    }

    function test_duplicateRolesDoNotDuplicateRows() {
        const rows = [
            { title: "Local Aurora" },
            { title: "Remote Aurora" }
        ]
        const model = createModel({
            sourceRows: rows,
            searchRoles: ["title", "title"],
            searchText: "local aurora"
        })

        compare(model.filteredRows, [rows[0]])
        compare(model.matchedCount, 1)
        model.destroy()
    }

    function test_categoryAndRowPredicatesRunInOrderAndOverrideTokenSearch() {
        const rows = [
            { title: "Does not match", available: true },
            { title: "Also unrelated", available: false },
            { title: "Still unrelated", available: true }
        ]
        const seen = []
        const model = createModel({
            sourceRows: rows,
            searchRoles: ["title"],
            searchText: "nothing here",
            categoryPredicate: function(rowIndex, row) {
                seen.push("category" + rowIndex)
                return row.available
            },
            rowPredicate: function(rowIndex, row, tokens) {
                seen.push("row" + rowIndex)
                return tokens.length === 2 && rowIndex === 0
            }
        })

        compare(model.filteredRows, [rows[0]])
        compare(seen, ["category0", "row0", "category1", "category2", "row2"])
        compare(model.matchedCount, 1)
        compare(model.totalCount, 3)
        model.editable = true
        verify(model.editable)
        model.destroy()
    }
}
