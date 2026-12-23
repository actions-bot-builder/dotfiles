pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls as QQC
import Watchers.Native 1.0 as Native

// A QTableView with the style's table chrome, for ordinary row data:
//
//     Table {
//         columns: [{ title: "ID", role: "id", width: 48 },
//                   { title: "Title", role: "title", editable: true },
//                   { title: "Status", role: "status", width: 96, editable: true,
//                     options: ["Running", "Ended", "Completed"] }]
//         rows: model
//     }
//
// The header is @elevated with the 2px white highlight from CE_HeaderSection,
// 1px @artwork-border dividers between sections and @text labels; rows take
// @surface / @alternate, the current row a 2px-inset @selection rounded fill,
// and cells the @text ink with an 8px gutter. Clicking a header sorts by that
// column; clicking a row sets currentIndex and emits rowClicked.
//
// An `editable` column opens an in-cell editor on double click, as the widget
// table's edit triggers do: a text field, or a combo box when the column lists
// `options` (the same cells show a chevron at rest). Committing writes the new
// value into the row object and emits cellEdited, which is the page's cue to
// persist it.
Item {
    id: table

    /// [{ title, role, width?, align?, editable?, options?, type? }] - width
    /// is optional; type: "actions" reads an action array from `role` or `actions`.
    property var columns: []
    /// Array of objects or a CommonUi.EntityListModel; each column reads
    /// `row[column.role]`. Model-backed rows preserve dynamic role updates.
    property var rows: []
    property int rowHeight: Theme.tableRowHeight > 0
                            ? Theme.tableRowHeight : Theme.controlHeight + 2
    property int currentIndex: -1
    property int sortColumn: -1
    property int sortOrder: Qt.AscendingOrder
    /// Persistent column state key. Empty disables state reads and writes.
    property string persistenceKey: ""
    /// Settings adapter; defaults to the atomic native QML settings service.
    /// Hosts and tests may supply an object with loadState/saveState/clearState.
    property var settingsStore: Native.NativeSettings
    /// Custom labels indexed by original column index.
    property var columnLabels: ({})
    /// First-run or column-count-change widths indexed by original column index.
    property var defaultColumnWidths: ({})
    /// Widths that always override a stored or default width.
    property var fixedColumnWidths: ({})
    /// Column that receives leftover width. -1 shares it across flexible
    /// columns; -2 (`lastVisibleColumn`) selects the rightmost visible column.
    property int flexColumn: -1
    readonly property int lastVisibleColumn: -2
    property int minimumFlexWidth: 60
    property bool headerMenuEnabled: true
    property int saveDelayMs: 400
    /// Original column indices hidden from the header and every row.
    property var hiddenColumns: []
    /// Original column indices in their displayed order.
    property var columnOrder: []
    /// User-resized widths indexed by original column index; zero uses the spec width.
    property var columnWidths: []
    property bool columnResizingEnabled: true
    property bool columnReorderingEnabled: true
    property bool rowReorderingEnabled: false
    /// Paint a full-width hover band on rows, matching TableWidget's opt-in overlay.
    property bool hoverRowHighlight: false
    /// Currently hovered displayed row, or -1. Useful to coordinate row actions.
    property int hoveredRowIndex: -1
    /// Sorted/display row index after which to draw a soft section divider; -1 disables it.
    property int dividerAfterRow: -1
    property color dividerColor: Theme.elevated
    property int minimumColumnWidth: Tokens.tableMinSectionSize
    property bool layoutStateRestored: false
    readonly property bool restoredFromState: _restoredFromState
    property bool _restoredFromState: false
    property bool _stateCleared: false
    property bool _resettingLayout: false
    property bool _restoringLayout: false
    /// The cell being edited, in view (sorted) coordinates: -1 when idle.
    property int editRow: -1
    property int editColumn: -1
    property var editValue
    readonly property bool editing: editRow >= 0 && editColumn >= 0
    readonly property bool modelBackedRows: !!rows && !Array.isArray(rows)
                                               && typeof rows.rowAt === "function"
    readonly property int rowCount: modelBackedRows ? Math.max(0, Number(rows.count) || 0)
                                                     : (Array.isArray(rows) ? rows.length : 0)

    onHoverRowHighlightChanged: {
        if (!hoverRowHighlight)
            hoveredRowIndex = -1
    }

    signal rowClicked(int index)
    signal cellEdited(int row, string role, var value)
    signal rowReordered(int fromIndex, int toIndex)
    signal columnLayoutChanged()
    signal cellActionTriggered(int row, int column, int actionIndex, var action)

    implicitWidth: 420
    implicitHeight: header.height + Math.min(rowCount, 10) * rowHeight

    // The shared strip measures its own height from the header font, the way
    // applyTableStyle() sizes the C++ header.
    readonly property int headerHeight: header.height
    readonly property var visibleColumnIndices: {
        const order = normalizedColumnOrder()
        return order.filter((index) => hiddenColumns.indexOf(index) === -1)
    }

    readonly property var sortedSourceIndices: {
        // The native model's revision is an explicit dependency: row data can
        // change without replacing the model object or changing its count.
        const revision = modelBackedRows ? Number(rows.revision) || 0 : 0
        const indices = []
        if (revision < 0)
            return indices
        for (let index = 0; index < rowCount; ++index)
            indices.push(index)
        if (sortColumn < 0 || sortColumn >= columns.length)
            return indices

        const role = columns[sortColumn].role
        const direction = sortOrder === Qt.DescendingOrder ? -1 : 1
        return indices.sort((leftIndex, rightIndex) => {
            const left = rowForViewIndex(leftIndex)
            const right = rowForViewIndex(rightIndex)
            const a = left ? left[role] : undefined
            const b = right ? right[role] : undefined
            if (typeof a === "number" && typeof b === "number")
                return (a - b) * direction
            return String(a).localeCompare(String(b)) * direction
        })
    }

    readonly property var sortedRows: {
        const result = []
        const indices = sortedSourceIndices
        for (let index = 0; index < indices.length; ++index)
            result.push(rowForViewIndex(indices[index]))
        return result
    }

    function rowForViewIndex(index) {
        if (index < 0 || index >= rowCount)
            return null
        return modelBackedRows ? rows.rowAt(index) : rows[index]
    }

    function cellText(row, column) {
        const role = column.role !== undefined ? column.role : "title"
        const value = row ? row[role] : undefined
        return value === undefined || value === null ? "" : String(value)
    }

    function columnEditable(index) {
        const column = columns[index]
        return !!(column && column.editable)
    }

    function columnOptions(index) {
        const column = columns[index]
        return column && column.options ? column.options : []
    }

    function cellActions(row, column) {
        if (!row || !column)
            return []
        if (column.actionsRole !== undefined)
            return row[column.actionsRole] || []
        if (column.role !== undefined && row[column.role] !== undefined)
            return row[column.role] || []
        return column.actions || []
    }

    function beginEdit(row, column) {
        if (row < 0 || row >= sortedRows.length || !columnEditable(column))
            return
        currentIndex = row
        editRow = row
        editColumn = column
        editValue = cellText(sortedRows[row], columns[column])
    }

    /// Writes `value` into the cell's row object, then closes the editor.
    function commitEdit(value) {
        if (!editing)
            return
        const rowIndex = editRow
        const columnIndex = editColumn
        const row = sortedRows[rowIndex]
        const column = columns[columnIndex]
        const committedValue = value === undefined ? editValue : value
        const role = column && column.role !== undefined ? column.role : "title"
        // Close before changing the model. Replacing rows can make the editor
        // lose focus and emit editingFinished again; the second call must see
        // the table as idle rather than recursively committing the same edit.
        cancelEdit()
        if (row && column) {
            if (modelBackedRows) {
                const modelIndex = sortedSourceIndices[rowIndex]
                if (typeof rows.setValue === "function")
                    rows.setValue(modelIndex, role, committedValue)
            } else if (Array.isArray(rows)) {
            // Replace the row before changing its role. Mutating the object
            // first can invalidate sortedRows while ListView is rebuilding its
            // delegates, producing a binding loop for plain JavaScript rows.
                const sourceIndex = rows.indexOf(row)
                if (sourceIndex >= 0) {
                    const updatedRow = Object.assign({}, row)
                    updatedRow[role] = committedValue
                    const nextRows = rows.slice()
                    nextRows[sourceIndex] = updatedRow
                    rows = nextRows
                } else {
                    row[role] = committedValue
                }
            } else {
                row[role] = committedValue
            }
            table.cellEdited(rowIndex, role, committedValue)
        }
    }

    function cancelEdit() {
        editRow = -1
        editColumn = -1
        editValue = undefined
    }

    function normalizedColumnOrder() {
        const order = []
        const seen = ({})
        if (columnOrder && columnOrder.length === columns.length) {
            for (let i = 0; i < columnOrder.length; ++i) {
                const index = Number(columnOrder[i])
                if (index >= 0 && index < columns.length && !seen[index]) {
                    seen[index] = true
                    order.push(index)
                }
            }
        }
        for (let i = 0; i < columns.length; ++i) {
            if (!seen[i])
                order.push(i)
        }
        return order
    }

    function mappedWidth(widths, index) {
        if (!widths || index < 0)
            return 0
        const candidate = widths[index]
        const width = Number(candidate)
        return Number.isFinite(width) && width > 0 ? Math.round(width) : 0
    }

    function configuredColumnWidth(index) {
        const fixed = mappedWidth(fixedColumnWidths, index)
        if (fixed > 0)
            return fixed
        const stored = mappedWidth(columnWidths, index)
        if (stored > 0)
            return stored
        const defaultWidth = mappedWidth(defaultColumnWidths, index)
        if (defaultWidth > 0)
            return defaultWidth
        const column = columns[index]
        const declared = column ? Number(column.width) : 0
        return Number.isFinite(declared) && declared > 0 ? Math.round(declared) : 0
    }

    function isFixedColumn(index) {
        return mappedWidth(fixedColumnWidths, index) > 0
    }

    function flexColumnIndex() {
        let candidate = flexColumn
        if (candidate === lastVisibleColumn)
            candidate = visibleColumnIndices.length > 0
                    ? visibleColumnIndices[visibleColumnIndices.length - 1] : -1
        if (candidate < 0 || candidate >= columns.length
                || visibleColumnIndices.indexOf(candidate) < 0 || isFixedColumn(candidate))
            return -1
        return candidate
    }

    function columnLabel(index) {
        if (index < 0 || index >= columns.length)
            return qsTr("Column %1").arg(index + 1)
        const custom = columnLabels ? columnLabels[index] : undefined
        if (custom !== undefined && custom !== null && String(custom).length > 0)
            return String(custom)
        const column = columns[index] || ({})
        if (column.title !== undefined && String(column.title).length > 0)
            return String(column.title)
        if (column.accessibleText !== undefined && String(column.accessibleText).length > 0)
            return String(column.accessibleText)
        if (column.toolTip !== undefined && String(column.toolTip).length > 0)
            return String(column.toolTip)
        return qsTr("Column %1").arg(index + 1)
    }

    function setColumnLabel(index, label) {
        if (index < 0 || index >= columns.length)
            return
        const next = Object.assign({}, columnLabels || ({}))
        if (label === undefined || label === null || String(label).length === 0)
            delete next[index]
        else
            next[index] = String(label)
        columnLabels = next
    }

    function setColumnLabels(labels) {
        columnLabels = Object.assign({}, labels || ({}))
    }

    function setDefaultWidths(widths) {
        defaultColumnWidths = Object.assign({}, widths || ({}))
        columnLayoutChanged()
    }

    function setFixedWidths(widths) {
        fixedColumnWidths = Object.assign({}, widths || ({}))
        columnLayoutChanged()
    }

    function setFlexColumn(index) {
        const next = Number(index)
        flexColumn = Number.isInteger(next) ? next : -1
        columnLayoutChanged()
    }

    function setMinimumFlexWidth(width) {
        const next = Number(width)
        minimumFlexWidth = Number.isFinite(next) ? Math.max(0, Math.round(next)) : 60
        columnLayoutChanged()
    }

    function setHeaderMenuEnabled(enabled) {
        headerMenuEnabled = Boolean(enabled)
    }

    function isColumnVisible(index) {
        return index >= 0 && index < columns.length && hiddenColumns.indexOf(index) < 0
    }

    function refreshFlexColumn() {
        columnLayoutChanged()
    }

    function setSaveDelayMs(milliseconds) {
        const next = Number(milliseconds)
        saveDelayMs = Number.isFinite(next) ? Math.max(0, Math.round(next)) : 400
    }

    function setColumnVisible(index, visible) {
        if (index < 0 || index >= columns.length)
            return
        if (isColumnVisible(index) === Boolean(visible))
            return
        const next = (hiddenColumns || []).slice()
        const position = next.indexOf(index)
        if (visible && position >= 0)
            next.splice(position, 1)
        else if (!visible && position < 0 && visibleColumnIndices.length > 1)
            next.push(index)
        hiddenColumns = next
        columnLayoutChanged()
        scheduleLayoutSave()
    }

    function setColumnOrder(order) {
        const next = []
        const seen = ({})
        if (!order || typeof order.length !== "number")
            return
        for (let i = 0; i < order.length; ++i) {
            const index = Number(order[i])
            if (index >= 0 && index < columns.length && !seen[index]) {
                seen[index] = true
                next.push(index)
            }
        }
        for (let i = 0; i < columns.length; ++i) {
            if (!seen[i])
                next.push(i)
        }
        columnOrder = next
        columnLayoutChanged()
        scheduleLayoutSave()
    }

    function moveColumn(fromIndex, toIndex) {
        const next = visibleColumnIndices.slice()
        const from = next.indexOf(fromIndex)
        const to = next.indexOf(toIndex)
        if (from < 0 || to < 0 || from === to)
            return
        next.splice(from, 1)
        next.splice(to, 0, fromIndex)
        // Keep hidden columns in their previous relative positions at the end;
        // visibility and ordering remain independent settings.
        const combined = next
        const fullOrder = normalizedColumnOrder()
        for (let i = 0; i < fullOrder.length; ++i) {
            const index = fullOrder[i]
            if (hiddenColumns.indexOf(index) >= 0)
                combined.push(index)
        }
        setColumnOrder(combined)
    }

    function setColumnWidth(index, width) {
        if (index < 0 || index >= columns.length || isFixedColumn(index))
            return
        const next = (columnWidths || []).slice()
        while (next.length < columns.length)
            next.push(0)
        next[index] = Math.max(minimumColumnWidth, Math.round(width))
        columnWidths = next
        columnLayoutChanged()
        scheduleLayoutSave()
    }

    function resetColumnWidth(index) {
        if (index < 0 || index >= columns.length || isFixedColumn(index))
            return
        const next = (columnWidths || []).slice()
        while (next.length < columns.length)
            next.push(0)
        next[index] = 0
        columnWidths = next
        columnLayoutChanged()
        scheduleLayoutSave()
    }

    // Fixed, stored and default widths take precedence. With no flex column,
    // unconfigured visible columns share the remaining area. A configured flex
    // column takes all remaining space while other unconfigured sections keep
    // the table's minimum column width.
    function columnWidth(index) {
        if (index < 0 || index >= columns.length || !isColumnVisible(index))
            return 0

        const visible = visibleColumnIndices
        const flexIndex = flexColumnIndex()
        let configuredTotal = 0
        let flexibleCount = 0
        for (let i = 0; i < visible.length; ++i) {
            const columnIndex = visible[i]
            if (columnIndex === flexIndex)
                continue
            const width = configuredColumnWidth(columnIndex)
            if (width > 0) {
                configuredTotal += width
            } else if (flexIndex >= 0) {
                configuredTotal += minimumColumnWidth
            } else {
                ++flexibleCount
            }
        }

        if (index === flexIndex)
            return Math.max(Math.max(minimumColumnWidth, minimumFlexWidth),
                            table.width - configuredTotal)

        const configuredWidth = configuredColumnWidth(index)
        if (configuredWidth > 0)
            return configuredWidth
        if (flexIndex >= 0)
            return minimumColumnWidth

        const available = Math.max(0, table.width - configuredTotal)
        return flexibleCount > 0 ? Math.floor(available / flexibleCount) : 0
    }

    function restoreLayout() {
        if (layoutStateRestored)
            return
        layoutStateRestored = true
        _restoredFromState = false
        try {
            if (persistenceKey.length === 0)
                return
            if (!settingsStore || typeof settingsStore.loadState !== "function")
                return
            const saved = settingsStore.loadState(persistenceKey)
            if (!saved)
                return
            const state = JSON.parse(JSON.stringify(saved))
            if (!Array.isArray(state.order) || state.order.length !== columns.length
                    || !Array.isArray(state.widths) || state.widths.length !== columns.length
                    || !Array.isArray(state.hidden))
                return

            const nextOrder = []
            const seenOrder = ({})
            for (let i = 0; i < state.order.length; ++i) {
                const index = Number(state.order[i])
                if (!Number.isInteger(index) || index < 0 || index >= columns.length
                        || seenOrder[index])
                    return
                seenOrder[index] = true
                nextOrder.push(index)
            }
            const nextWidths = []
            for (let i = 0; i < state.widths.length; ++i) {
                const width = Number(state.widths[i])
                if (!Number.isInteger(width) || width < 0)
                    return
                nextWidths.push(width)
            }
            const nextHidden = []
            for (let i = 0; i < state.hidden.length; ++i) {
                const index = Number(state.hidden[i])
                if (!Number.isInteger(index) || index < 0 || index >= columns.length
                        || nextHidden.indexOf(index) >= 0)
                    return
                nextHidden.push(index)
            }
            if (columns.length > 0 && nextHidden.length >= columns.length)
                return

            _restoredFromState = true
            _restoringLayout = true
            try {
                columnOrder = nextOrder
                columnWidths = nextWidths
                hiddenColumns = nextHidden
                if (state.sortColumn >= -1 && state.sortColumn < columns.length)
                    sortColumn = state.sortColumn
                if (state.sortOrder === Qt.AscendingOrder || state.sortOrder === Qt.DescendingOrder)
                    sortOrder = state.sortOrder
            } finally {
                _restoringLayout = false
            }
        } catch (error) {
            // Invalid or unavailable user state leaves the declared layout intact.
        } finally {
            columnLayoutChanged()
        }
    }

    function persistLayout() {
        if (persistenceKey.length === 0 || _stateCleared
                || !settingsStore || typeof settingsStore.saveState !== "function")
            return false
        return settingsStore.saveState(persistenceKey, {
            order: normalizedColumnOrder(),
            widths: columns.map((column, index) => mappedWidth(columnWidths, index)),
            hidden: hiddenColumns,
            sortColumn: sortColumn,
            sortOrder: sortOrder
        })
    }

    function scheduleLayoutSave() {
        if (_resettingLayout || _restoringLayout)
            return
        if (persistenceKey.length > 0) {
            _stateCleared = false
            if (saveDelayMs <= 0) {
                layoutSaveTimer.stop()
                persistLayout()
                return
            }
            layoutSaveTimer.restart()
        }
    }

    function restore() {
        layoutStateRestored = false
        restoreLayout()
    }

    function save() {
        layoutSaveTimer.stop()
        _stateCleared = false
        return persistLayout()
    }

    function resetColumnState() {
        if (persistenceKey.length > 0) {
            if (!settingsStore || typeof settingsStore.clearState !== "function"
                    || !settingsStore.clearState(persistenceKey))
                return false
        }

        layoutSaveTimer.stop()
        _resettingLayout = true
        columnOrder = columns.map((column, index) => index)
        columnWidths = []
        hiddenColumns = []
        sortColumn = -1
        sortOrder = Qt.AscendingOrder
        _resettingLayout = false
        _stateCleared = true
        _restoredFromState = false
        layoutStateRestored = true
        columnLayoutChanged()
        return true
    }

    function clearState() {
        return resetColumnState()
    }

    function moveRow(fromIndex, toIndex) {
        if (!rowReorderingEnabled || sortColumn >= 0 || !Array.isArray(rows)
                || fromIndex < 0 || toIndex < 0 || fromIndex >= rows.length || toIndex >= rows.length
                || fromIndex === toIndex)
            return
        const next = rows.slice()
        const moved = next.splice(fromIndex, 1)[0]
        next.splice(toIndex, 0, moved)
        rows = next
        if (currentIndex === fromIndex)
            currentIndex = toIndex
        else if (fromIndex < currentIndex && toIndex >= currentIndex)
            currentIndex -= 1
        else if (fromIndex > currentIndex && toIndex <= currentIndex)
            currentIndex += 1
        rowReordered(fromIndex, toIndex)
    }

    function toggleSort(index) {
        if (sortColumn === index) {
            sortOrder = sortOrder === Qt.AscendingOrder ? Qt.DescendingOrder : Qt.AscendingOrder
        } else {
            sortColumn = index
            sortOrder = Qt.AscendingOrder
        }
        scheduleLayoutSave()
    }

    onColumnsChanged: {
        if (!columnOrder || columnOrder.length !== columns.length)
            columnOrder = columns.map((column, index) => index)
        layoutStateRestored = false
        restoreLayout()
    }

    onPersistenceKeyChanged: {
        layoutStateRestored = false
        _stateCleared = false
        restoreLayout()
    }

    onSettingsStoreChanged: {
        layoutStateRestored = false
        _stateCleared = false
        restoreLayout()
    }

    onSortColumnChanged: scheduleLayoutSave()
    onSortOrderChanged: scheduleLayoutSave()

    Component.onCompleted: restoreLayout()
    Component.onDestruction: {
        layoutSaveTimer.stop()
        persistLayout()
    }

    Rectangle {
        anchors.fill: parent
        radius: Theme.cardRadius
        color: Theme.surface
        border.width: 1
        border.color: Theme.borderSubtle
        clip: true
    }

    TableHeader {
        id: header

        width: parent.width

        Row {
            anchors.fill: parent

            Repeater {
                model: table.visibleColumnIndices

                Item {
                    id: section
                    required property int index
                    required property var modelData

                    // Repeater over a JS array: modelData and index arrive as
                    // context properties, bound here so the inner items do not
                    // have to rely on dynamic scope.
                    property int columnIndex: modelData
                    property int displayIndex: index
                    property var column: table.columns[columnIndex]

                    width: table.columnWidth(columnIndex)
                    height: header.height

                    Text {
                        renderType: Text.NativeRendering
                        anchors.fill: parent
                        anchors.leftMargin: Theme.smallPadding
                        anchors.rightMargin: Theme.smallPadding + (table.sortColumn === section.columnIndex ? Theme.space16 : 0)
                        text: table.columnLabel(section.columnIndex)
                        textFormat: Text.PlainText
                        color: Theme.text
                        font.family: Theme.fontFamily
                        font.pixelSize: Theme.smFontSize
                        font.weight: Font.DemiBold
                        verticalAlignment: Text.AlignVCenter
                        elide: Text.ElideRight
                    }

                    Text {
                        renderType: Text.NativeRendering
                        anchors.right: parent.right
                        anchors.rightMargin: Theme.space4
                        anchors.verticalCenter: parent.verticalCenter
                        visible: table.sortColumn === section.columnIndex
                        text: table.sortOrder === Qt.AscendingOrder ? "▴" : "▾"
                        color: Theme.accent
                        font.family: Theme.fontFamily
                        font.pixelSize: Theme.smallFontSize
                    }

                    // CE_HeaderSection: a 1px divider on every section but the last.
                    Rectangle {
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.bottom: parent.bottom
                        width: 1
                        color: Theme.artworkBorder
                        visible: section.displayIndex < table.visibleColumnIndices.length - 1
                    }

                    HoverHandler {
                        cursorShape: Qt.PointingHandCursor
                    }

                    TapHandler {
                        onTapped: table.toggleSort(section.columnIndex)
                    }

                    DragHandler {
                        id: columnDrag
                        target: null
                        enabled: table.columnReorderingEnabled
                        onActiveChanged: {
                            if (active && !table.columnOrder.length)
                                table.columnOrder = table.columns.map((column, i) => i)
                        }
                    }

                    Drag.active: columnDrag.active
                    Drag.hotSpot.x: section.width / 2
                    Drag.hotSpot.y: section.height / 2

                    DropArea {
                        anchors.fill: parent
                        onDropped: (drop) => {
                            if (drop.source && drop.source.columnIndex !== undefined)
                                table.moveColumn(drop.source.columnIndex, section.columnIndex)
                        }
                    }

                    MouseArea {
                        id: resizeHandle
                        visible: table.columnResizingEnabled
                                 && !table.isFixedColumn(section.columnIndex)
                        x: parent.width - width
                        width: Tokens.tableHeaderMinHeight / 3
                        height: parent.height
                        cursorShape: Qt.SplitHCursor
                        acceptedButtons: Qt.LeftButton
                        property real startWidth: 0
                        property real startX: 0

                        onPressed: (mouse) => {
                            startWidth = table.columnWidth(section.columnIndex)
                            startX = mapToItem(table, mouse.x, mouse.y).x
                        }
                        onPositionChanged: (mouse) => {
                            if (!pressed)
                                return
                            const pointerX = mapToItem(table, mouse.x, mouse.y).x
                            table.setColumnWidth(section.columnIndex, startWidth + pointerX - startX)
                        }
                        onDoubleClicked: table.resetColumnWidth(section.columnIndex)
                    }
                }
            }
        }

        // A right-click context menu is not a pointer affordance: the header
        // keeps the arrow cursor, as Qt Widgets does.
        // click-cursor: exempt
        TapHandler {
            enabled: table.headerMenuEnabled
            acceptedButtons: Qt.RightButton
            onTapped: headerMenu.popup(0, header.height)
        }
    }

    ListView {
        id: view

        anchors.top: header.bottom
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        clip: true
        model: table.sortedRows
        boundsBehavior: Flickable.StopAtBounds

        ScrollBar.vertical: ScrollBar { id: vbar }

        delegate: Rectangle {
            id: row
            required property int index
            required property var modelData

            // ListView over a JS array: the entry is modelData and the position
            // is index, both context properties.
            property var rowData: modelData
            property int rowIndex: index

            width: view.width - (vbar.visible ? vbar.width : 0)
            height: table.rowHeight
            color: rowIndex % 2 ? Theme.tableRowAlternateBg : Theme.controlTableRowEven

            Rectangle {
                objectName: "tableRowHoverBand"
                anchors.fill: parent
                color: Theme.controlTableRowHover
                visible: table.hoverRowHighlight && hover.hovered
            }

            // CE_ItemViewItem: the current row is @selection, inset 2px and
            // rounded at the small radius, so it does not touch its neighbours.
            Rectangle {
                anchors.fill: parent
                anchors.margins: 2
                radius: Theme.xsRadius
                color: Theme.controlTableRowSelected
                visible: row.rowIndex === table.currentIndex
            }

            Row {
                anchors.fill: parent

                Repeater {
                    model: table.visibleColumnIndices

                    Item {
                        id: cell
                        required property int index
                        required property var modelData

                        property int columnIndex: modelData
                        property var column: table.columns[columnIndex]
                        readonly property bool editingThis: table.editing
                                                                && table.editRow === row.rowIndex
                                                                && table.editColumn === cell.columnIndex

                        width: table.columnWidth(columnIndex)
                        height: row.height

                        Text {
                            renderType: Text.NativeRendering
                            anchors.fill: parent
                            anchors.leftMargin: Theme.smallPadding
                            // Room for the chevron an option cell shows at rest.
                            anchors.rightMargin: Theme.smallPadding
                                                 + (cell.column.options ? Theme.space16 : 0)
                            visible: !cell.editingThis && cell.column.type !== "actions"
                            text: table.cellText(row.rowData, cell.column)
                            textFormat: Text.PlainText
                            color: Theme.text
                            font.family: Theme.fontFamily
                            font.pixelSize: Theme.smFontSize
                            horizontalAlignment: cell.column.align !== undefined
                                                 ? cell.column.align : Text.AlignLeft
                            verticalAlignment: Text.AlignVCenter
                            elide: Text.ElideRight
                        }

                        TableActionColumn {
                            anchors.fill: parent
                            visible: cell.column.type === "actions"
                            actions: table.cellActions(row.rowData, cell.column)
                            onActionTriggered: (actionIndex, action) =>
                                table.cellActionTriggered(row.rowIndex, cell.columnIndex, actionIndex, action)
                        }

                        // The dropdown affordance a combo cell carries: the
                        // table's editable cells read as editable before the
                        // first click.
                        // drawChevron() at cell scale: the same 1.6px stroked
                        // chevron the combo field uses, in @dim-text so it reads
                        // as an affordance rather than a value.
                        Canvas {
                            width: 10
                            height: 10
                            anchors.right: parent.right
                            anchors.rightMargin: Theme.space8
                            anchors.verticalCenter: parent.verticalCenter
                            visible: !cell.editingThis && !!cell.column.options

                            onPaint: {
                                const ctx = getContext("2d")
                                ctx.reset()
                                ctx.strokeStyle = Theme.dimText
                                ctx.lineWidth = 1.6
                                ctx.lineCap = "round"
                                ctx.lineJoin = "round"
                                ctx.beginPath()
                                ctx.moveTo(1, 2)
                                ctx.lineTo(width / 2, height - 2)
                                ctx.lineTo(width - 1, 2)
                                ctx.stroke()
                            }
                        }

                        // The in-cell editor. A text column gets the field, an
                        // option column the combo box the widget table uses.
                        TextField {
                            anchors.fill: parent
                            anchors.margins: 1
                            objectName: "tableTextEditor"
                            visible: cell.editingThis && !cell.column.options
                            text: table.cellText(row.rowData, cell.column)
                            font.pixelSize: Theme.smFontSize
                            onTextChanged: {
                                if (cell.editingThis)
                                    table.editValue = text
                            }
                            onEditingFinished: table.commitEdit(text)
                            Keys.onEscapePressed: event => {
                                table.cancelEdit()
                                event.accepted = true
                            }

                            Component.onCompleted: if (visible) forceActiveFocus()
                            onVisibleChanged: if (visible) forceActiveFocus()
                        }

                        ComboBox {
                            anchors.fill: parent
                            anchors.margins: 1
                            objectName: "tableComboEditor"
                            visible: cell.editingThis && !!cell.column.options
                            model: cell.column.options ? cell.column.options : []
                            readonly property string current: table.cellText(row.rowData, cell.column)
                            function activateEditor() {
                                const list = cell.column.options || []
                                currentIndex = Math.max(0, list.indexOf(current))
                                forceActiveFocus()
                            }
                            function commitWhenClosed() {
                                Qt.callLater(() => {
                                    if (cell.editingThis && !popupOpen && !activeFocus)
                                        table.commitEdit(model[currentIndex])
                                })
                            }
                            Component.onCompleted: if (visible) activateEditor()
                            onVisibleChanged: if (visible) activateEditor()
                            onActiveFocusChanged: if (!activeFocus) commitWhenClosed()
                            onPopupOpenChanged: if (!popupOpen) commitWhenClosed()
                            onActivated: (index) => table.commitEdit(model[index])
                            Keys.onEscapePressed: event => {
                                table.cancelEdit()
                                event.accepted = true
                            }
                        }

                        // Cell selection and editing keep the arrow cursor, as
                        // QTableView does; the action is the table's, not a link.
                        // click-cursor: exempt
                        TapHandler {
                            onTapped: {
                                if (table.editing && !cell.editingThis)
                                    table.commitEdit(table.editValue)
                            }
                            onDoubleTapped: table.beginEdit(row.rowIndex, cell.columnIndex)
                        }
                    }
                }
            }

            HoverHandler {
                id: hover
                onHoveredChanged: {
                    if (!table.hoverRowHighlight)
                        return
                    table.hoveredRowIndex = hover.hovered ? row.rowIndex
                                                     : (table.hoveredRowIndex === row.rowIndex
                                                        ? -1 : table.hoveredRowIndex)
                }
            }

            // Row selection keeps the arrow cursor, matching QTableView.
            // click-cursor: exempt
            TapHandler {
                onTapped: {
                    if (table.editing && table.editRow !== row.rowIndex)
                        table.commitEdit(table.editValue)
                    table.currentIndex = row.rowIndex
                    table.rowClicked(row.rowIndex)
                }
            }

            DragHandler {
                id: rowDrag
                target: null
                enabled: table.rowReorderingEnabled && table.sortColumn < 0 && !table.editing
            }
            Drag.active: rowDrag.active
            Drag.hotSpot.x: row.width / 2
            Drag.hotSpot.y: row.height / 2

            DropArea {
                anchors.fill: parent
                onDropped: (drop) => {
                    if (drop.source && drop.source.rowIndex !== undefined)
                        table.moveRow(drop.source.rowIndex, row.rowIndex)
                }
            }

            Rectangle {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                height: 1
                color: Theme.borderSubtle
                visible: row.rowIndex < view.count - 1
            }

            Rectangle {
                id: sectionDivider
                objectName: "tableSectionDivider"
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                y: parent.height - 2
                height: 5
                z: 2
                visible: row.rowIndex === table.dividerAfterRow
                gradient: Gradient {
                    orientation: Gradient.Vertical
                    GradientStop { position: 0.0; color: Qt.rgba(table.dividerColor.r, table.dividerColor.g, table.dividerColor.b, 0) }
                    GradientStop { position: 0.5; color: Qt.rgba(table.dividerColor.r, table.dividerColor.g, table.dividerColor.b, 0.11) }
                    GradientStop { position: 1.0; color: Qt.rgba(table.dividerColor.r, table.dividerColor.g, table.dividerColor.b, 0) }
                }
            }
        }

        Text {
            renderType: Text.NativeRendering
            anchors.centerIn: parent
            visible: view.count === 0
            text: qsTr("No rows")
            color: Theme.muted
            font.family: Theme.fontFamily
            font.pixelSize: Theme.smFontSize
        }
    }

    QQC.Menu {
        id: headerMenu
        parent: table
        title: qsTr("Visible Columns")

        Repeater {
            model: table.columns

            delegate: QQC.MenuItem {
                required property int index
                required property var modelData

                text: table.columnLabel(index)
                checkable: true
                checked: table.hiddenColumns.indexOf(index) === -1
                enabled: checked || table.visibleColumnIndices.length > 1
                onTriggered: table.setColumnVisible(index, checked)
            }
        }

        QQC.MenuSeparator { }

        QQC.MenuItem {
            text: qsTr("Reset Column Layout")
            onTriggered: table.resetColumnState()
        }
    }

    Timer {
        id: layoutSaveTimer
        interval: Math.max(0, table.saveDelayMs)
        repeat: false
        onTriggered: table.persistLayout()
    }
}
