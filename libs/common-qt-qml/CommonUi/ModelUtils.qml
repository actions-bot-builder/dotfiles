pragma Singleton

import QtQuick
import Watchers.Native 1.0 as Native
import "TextCase.js" as TextCase

// QML-side counterparts for the value and selection helpers in ModelUtils.
// Views pass selected row numbers and their model data explicitly because
// QtQuick views do not expose QAbstractItemView's QModelIndex API.
QtObject {
    function caseFold(text) {
        return TextCase.caseFold(text)
    }

    function searchTokens(query) {
        try {
            const native = Native.NativeTextUtils
            if (native && typeof native.searchTokens === "function")
                return native.searchTokens(String(query === undefined || query === null ? "" : query))
        } catch (error) {
            // Use the QML fallback when an older host plugin lacks the helper.
        }

        const tokens = []
        let token = ""
        let quoted = false
        let escaped = false
        const text = String(query === undefined || query === null ? "" : query)

        function flush() {
            if (token.length > 0) {
                tokens.push(caseFold(token))
                token = ""
            }
        }

        for (let index = 0; index < text.length; ++index) {
            const character = text.charAt(index)
            if (escaped) {
                token += character
                escaped = false
            } else if (quoted && character === "\\") {
                escaped = true
            } else if (character === '"') {
                quoted = !quoted
            } else if (!quoted && /\s/.test(character)) {
                flush()
            } else {
                token += character
            }
        }

        if (escaped)
            token += "\\"
        flush()
        return tokens
    }

    function sortedSelectedRows(selectedRows, currentRow, rowCount) {
        const rows = []
        if (selectedRows !== undefined && selectedRows !== null) {
            for (let index = 0; index < selectedRows.length; ++index) {
                const row = Number(selectedRows[index])
                if (Number.isInteger(row) && row >= 0
                        && (rowCount === undefined || row < rowCount)
                        && rows.indexOf(row) === -1) {
                    rows.push(row)
                }
            }
        }
        if (rows.length === 0 && currentRow !== undefined && currentRow !== null) {
            const row = Number(currentRow)
            if (Number.isInteger(row) && row >= 0
                    && (rowCount === undefined || row < rowCount)) {
                rows.push(row)
            }
        }
        rows.sort((left, right) => left - right)
        return rows
    }

    function rowText(row, rowIndex, role, extractor) {
        let value
        if (typeof extractor === "function") {
            value = extractor(row, rowIndex)
        } else if (row === undefined || row === null) {
            value = ""
        } else if (role === undefined || role === null || role === "display") {
            value = typeof row === "object" ? row.display : row
        } else {
            value = typeof row === "object" ? row[role] : ""
        }
        return value === undefined || value === null ? "" : String(value)
    }

    function selectedRowTexts(rows, selectedRows, currentRow, role, extractor) {
        const modelRows = rows || []
        const indexes = sortedSelectedRows(selectedRows, currentRow, modelRows.length)
        const texts = []
        for (let index = 0; index < indexes.length; ++index) {
            const text = rowText(modelRows[indexes[index]], indexes[index], role, extractor)
            if (text.length > 0)
                texts.push(text)
        }
        return texts
    }

    function copySelectedRowsText(rows, selectedRows, currentRow, clipboardCopy,
                                  role, extractor) {
        const texts = selectedRowTexts(rows, selectedRows, currentRow, role, extractor)
        if (texts.length === 0 || typeof clipboardCopy !== "function")
            return false
        return Boolean(clipboardCopy(texts.join("\n")))
    }
}
