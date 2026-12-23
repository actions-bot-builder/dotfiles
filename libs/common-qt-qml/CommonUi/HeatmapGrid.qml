pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls as QQC

// Transposable matrix of numeric cells. Cell objects use row/col/value and
// may provide displayText, tooltip, textColor and borderColor.
Item {
    id: control

    property var rowHeaders: []
    property var columnHeaders: []
    property var cells: []
    property bool transposed: false
    property int markedRow: -1
    property int markedColumn: -1
    property int cellWidth: 72
    property int cellHeight: 30
    property var colorRamp: null
    property color markedColor: Theme.accent

    readonly property int visibleRows: transposed ? columnHeaders.length : rowHeaders.length
    readonly property int visibleColumns: transposed ? rowHeaders.length : columnHeaders.length

    signal cellClicked(int row, int column, real value, var userData)
    signal cellDoubleClicked(int row, int column, real value, var userData)

    implicitWidth: (visibleColumns + 1) * cellWidth
    implicitHeight: (visibleRows + 1) * cellHeight

    function originalCoordinates(row, column) {
        return transposed ? { row: column, column: row } : { row: row, column: column }
    }

    function cellAt(row, column) {
        const coordinates = originalCoordinates(row, column)
        for (let i = 0; i < cells.length; ++i) {
            if (Number(cells[i].row) === coordinates.row && Number(cells[i].col) === coordinates.column)
                return cells[i]
        }
        return null
    }

    function fillForValue(value) {
        if (typeof colorRamp === "function")
            return colorRamp(value)
        const amount = Math.max(0, Math.min(1, Number(value)))
        return Qt.rgba(Theme.window.r + (Theme.accent.r - Theme.window.r) * amount,
                       Theme.window.g + (Theme.accent.g - Theme.window.g) * amount,
                       Theme.window.b + (Theme.accent.b - Theme.window.b) * amount, 1)
    }

    Grid {
        id: grid
        columns: control.visibleColumns + 1
        rows: control.visibleRows + 1

        Repeater {
            model: (control.visibleRows + 1) * (control.visibleColumns + 1)

            delegate: Rectangle {
                id: cellView
                required property int index

                readonly property int gridRow: Math.floor(index / (control.visibleColumns + 1))
                readonly property int gridColumn: index % (control.visibleColumns + 1)
                readonly property bool rowHeader: gridColumn === 0 && gridRow > 0
                readonly property bool columnHeader: gridRow === 0 && gridColumn > 0
                readonly property int dataRow: gridRow - 1
                readonly property int dataColumn: gridColumn - 1
                readonly property var cell: !rowHeader && !columnHeader && gridRow > 0 && gridColumn > 0
                                            ? control.cellAt(dataRow, dataColumn) : null
                readonly property var original: cell ? control.originalCoordinates(dataRow, dataColumn)
                                                       : { row: -1, column: -1 }
                readonly property bool marked: cell && original.row === control.markedRow
                                               && original.column === control.markedColumn

                width: control.cellWidth
                height: control.cellHeight
                color: gridRow === 0 || gridColumn === 0 ? Theme.elevated
                       : cell ? control.fillForValue(cell.value) : Theme.surface
                border.width: marked ? 2 : Tokens.geometryBorderWidth
                border.color: marked ? control.markedColor
                              : cell && cell.borderColor ? cell.borderColor : Theme.borderSubtle

                Text {
                    renderType: Text.NativeRendering
                    anchors.fill: parent
                    anchors.margins: Theme.space4
                    text: cellView.gridRow === 0 && cellView.gridColumn === 0 ? ""
                          : cellView.rowHeader ? control.transposed ? control.columnHeaders[cellView.dataRow]
                                                                  : control.rowHeaders[cellView.dataRow]
                          : cellView.columnHeader ? control.transposed ? control.rowHeaders[cellView.dataColumn]
                                                                      : control.columnHeaders[cellView.dataColumn]
                          : cellView.cell ? (cellView.cell.displayText !== undefined && String(cellView.cell.displayText).length > 0
                                             ? String(cellView.cell.displayText) : Number(cellView.cell.value).toFixed(1)) : ""
                    color: cellView.cell && cellView.cell.textColor ? cellView.cell.textColor : Theme.text
                    font.family: Theme.fontFamily
                    font.pixelSize: Theme.xsFontSize
                    horizontalAlignment: cellView.gridRow === 0 || cellView.gridColumn === 0
                                        ? Text.AlignLeft : Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                    elide: Text.ElideRight
                }

                HoverHandler { id: hover }
                QQC.ToolTip.visible: hover.hovered && cellView.cell && String(cellView.cell.tooltip || "").length > 0
                QQC.ToolTip.text: cellView.cell ? String(cellView.cell.tooltip || "") : ""

                Canvas {
                    anchors.fill: parent
                    anchors.margins: 2
                    visible: !!cellView.cell && !!cellView.cell.dashedBorder
                    onPaint: {
                        const context = getContext("2d")
                        context.clearRect(0, 0, width, height)
                        if (!cellView.cell || !cellView.cell.dashedBorder)
                            return
                        context.strokeStyle = cellView.cell.borderColor || Theme.border
                        context.lineWidth = 1
                        context.setLineDash([3, 2])
                        context.strokeRect(0.5, 0.5, Math.max(0, width - 1), Math.max(0, height - 1))
                    }
                    onVisibleChanged: requestPaint()
                }

                MouseArea {
                    anchors.fill: parent
                    enabled: !!cellView.cell && cellView.cell.selectable !== false
                    cursorShape: Qt.PointingHandCursor
                    onClicked: {
                        if (!cellView.cell)
                            return
                        const coordinates = cellView.original
                        control.cellClicked(coordinates.row, coordinates.column,
                                            Number(cellView.cell.value), cellView.cell.userData)
                    }
                    onDoubleClicked: {
                        if (!cellView.cell || cellView.cell.activatable === false)
                            return
                        const coordinates = cellView.original
                        control.cellDoubleClicked(coordinates.row, coordinates.column,
                                                  Number(cellView.cell.value), cellView.cell.userData)
                    }
                }
            }
        }
    }
}
