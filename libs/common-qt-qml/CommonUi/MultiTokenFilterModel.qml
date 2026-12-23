pragma ComponentBehavior: Bound

import QtQml
import CommonUi

// Array-backed counterpart to MultiTokenFilterProxyModel. Source rows must be
// replaced when their contents change so QML can reevaluate filteredRows.
QtObject {
    id: control

    property var sourceRows: []
    property var searchRoles: ["display"]
    property string searchText: ""
    property var rowPredicate: null
    property var categoryPredicate: null

    // QML array models do not expose Qt::ItemFlags. Consumers can use this
    // property when deciding whether their delegate should allow editing.
    property bool editable: false

    readonly property var tokens: ModelUtils.searchTokens(searchText)
    readonly property var filteredRows: filterRows()
    readonly property int matchedCount: filteredRows.length
    readonly property int totalCount: sourceRows && typeof sourceRows.length === "number"
                                      ? sourceRows.length : 0

    function filterRows() {
        // A QML `var` holding a JS array can cross a QObject property boundary
        // as QVariantList, which is array-like but does not pass Array.isArray.
        const rows = sourceRows && typeof sourceRows.length === "number" ? sourceRows : []
        const roles = searchRoles && typeof searchRoles.length === "number" ? searchRoles : []
        const queryTokens = tokens
        const filtered = []

        for (let rowIndex = 0; rowIndex < rows.length; ++rowIndex) {
            const row = rows[rowIndex]

            if (typeof categoryPredicate === "function"
                    && !categoryPredicate(rowIndex, row)) {
                continue
            }

            // A custom row predicate replaces the default role-based search,
            // matching the C++ proxy model's predicate precedence.
            if (typeof rowPredicate === "function") {
                if (rowPredicate(rowIndex, row, queryTokens))
                    filtered.push(row)
                continue
            }

            if (roles.length === 0)
                continue
            if (queryTokens.length === 0) {
                filtered.push(row)
                continue
            }

            let matchesEveryToken = true
            for (let tokenIndex = 0; tokenIndex < queryTokens.length; ++tokenIndex) {
                const token = queryTokens[tokenIndex]
                let tokenFound = false
                for (let roleIndex = 0; roleIndex < roles.length; ++roleIndex) {
                    const value = ModelUtils.rowText(row, rowIndex, roles[roleIndex])
                    if (ModelUtils.caseFold(value).indexOf(token) !== -1) {
                        tokenFound = true
                        break
                    }
                }
                if (!tokenFound) {
                    matchesEveryToken = false
                    break
                }
            }

            if (matchesEveryToken)
                filtered.push(row)
        }

        return filtered
    }
}
