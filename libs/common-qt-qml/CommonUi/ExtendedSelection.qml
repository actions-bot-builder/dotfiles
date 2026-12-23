pragma ComponentBehavior: Bound

import QtQuick
import QtQml

// Stable-key selection state for Quick views. Bind delegates to selectedKeys
// and route row clicks through selectIndex(index, modifiers).
QtObject {
    id: control

    property var listView: null
    property var sourceModel: null
    property string keyRole: "key"
    property var keyResolver: null
    property var selectedKeys: []
    property int anchorIndex: -1

    readonly property var selectedIndices: indicesForKeys(selectedKeys)
    readonly property var effectiveModel: sourceModel !== null
                                            ? sourceModel : (listView ? listView.model : null)

    signal selectionChanged(var keys)

    property Connections modelWatcher: Connections {
        target: control.effectiveModel && !Array.isArray(control.effectiveModel)
                ? control.effectiveModel : null
        ignoreUnknownSignals: true

        function onModelReset() { control.applySelection() }
        function onRowsInserted() { control.applySelection() }
        function onRowsMoved() { control.applySelection() }
        function onRowsRemoved() { control.applySelection() }
        function onDataChanged() { control.applySelection() }
        function onCountChanged() { control.applySelection() }
    }

    function rowCount() {
        if (!listView)
            return 0
        if (Array.isArray(effectiveModel))
            return effectiveModel.length
        if (effectiveModel && typeof effectiveModel.count === "number")
            return effectiveModel.count
        if (effectiveModel && typeof effectiveModel.rowCount === "function")
            return effectiveModel.rowCount()
        return typeof listView.count === "number" ? listView.count : 0
    }

    function rowAt(index) {
        if (index < 0 || index >= rowCount())
            return undefined
        if (Array.isArray(effectiveModel))
            return effectiveModel[index]
        if (effectiveModel && typeof effectiveModel.get === "function") {
            const row = effectiveModel.get(index)
            return row && row.modelData !== undefined ? row.modelData : row
        }
        if (typeof listView.itemAtIndex === "function") {
            const delegate = listView.itemAtIndex(index)
            if (delegate && delegate.modelData !== undefined)
                return delegate.modelData
        }
        return undefined
    }

    function keyAt(index) {
        const row = rowAt(index)
        if (row === undefined || row === null)
            return ""
        const key = typeof keyResolver === "function"
                ? keyResolver(row, index)
                : (typeof row === "object" ? row[keyRole] : row)
        return key === undefined || key === null ? "" : String(key)
    }

    function normalizedKeys(keys) {
        const result = []
        for (const value of Array.from(keys || [])) {
            const key = String(value)
            if (key.length > 0 && result.indexOf(key) === -1)
                result.push(key)
        }
        return result
    }

    function sameKeys(left, right) {
        if (left.length !== right.length)
            return false
        return left.every(key => right.indexOf(key) !== -1)
    }

    function indicesForKeys(keys) {
        const result = []
        const wanted = Array.from(keys || [])
        for (let index = 0; index < rowCount(); ++index) {
            if (wanted.indexOf(keyAt(index)) !== -1)
                result.push(index)
        }
        return result
    }

    function applySelection() {
        if (!listView)
            return []
        const indices = indicesForKeys(selectedKeys)
        listView.currentIndex = indices.length > 0 ? indices[0] : -1
        if (indices.length > 0 && typeof listView.positionViewAtIndex === "function")
            listView.positionViewAtIndex(indices[0], ListView.Contain)
        return indices
    }

    function setSelectedKeys(keys) {
        const next = normalizedKeys(keys)
        if (sameKeys(selectedKeys, next))
            return false
        selectedKeys = next
        applySelection()
        selectionChanged(next.slice(0))
        return true
    }

    function selectIndex(index, modifiers) {
        if (!listView || index < 0 || index >= rowCount())
            return false
        const key = keyAt(index)
        if (key.length === 0)
            return false
        const flags = Number(modifiers || 0)
        const shift = (flags & Qt.ShiftModifier) !== 0
        const controlKey = (flags & Qt.ControlModifier) !== 0
        let next
        if (shift && anchorIndex >= 0) {
            next = []
            const first = Math.min(anchorIndex, index)
            const last = Math.max(anchorIndex, index)
            for (let row = first; row <= last; ++row) {
                const rowKey = keyAt(row)
                if (rowKey.length > 0 && next.indexOf(rowKey) === -1)
                    next.push(rowKey)
            }
        } else if (controlKey) {
            next = selectedKeys.slice(0)
            const existing = next.indexOf(key)
            if (existing === -1)
                next.push(key)
            else
                next.splice(existing, 1)
            anchorIndex = index
        } else {
            next = [key]
            anchorIndex = index
        }
        if (shift && anchorIndex < 0)
            anchorIndex = index
        const changed = !sameKeys(selectedKeys, next)
        selectedKeys = next
        applySelection()
        if (changed)
            selectionChanged(next.slice(0))
        return true
    }

    function clear() {
        return setSelectedKeys([])
    }

    onEffectiveModelChanged: applySelection()
}
