pragma ComponentBehavior: Bound

import QtQuick
import QtQml

// Keeps a selected row by stable key across a model refresh. Call
// beginRebuild()/endRebuild() around replacing the model; call captureCurrent()
// from the view's currentIndexChanged handler to track interactive selection.
QtObject {
    id: control

    property var listView: null
    property string key: ""
    property string keyRole: "key"
    property var keyResolver: null
    property bool trackingCurrentChanges: true

    property bool _restoring: false

    signal restored(int index)

    function rowCount() {
        if (!listView)
            return 0
        if (typeof listView.count === "number")
            return listView.count
        if (listView.model && typeof listView.model.count === "number")
            return listView.model.count
        if (Array.isArray(listView.model))
            return listView.model.length
        return 0
    }

    function rowAt(index) {
        if (!listView || index < 0 || index >= rowCount())
            return undefined
        if (typeof listView.itemAtIndex === "function") {
            const delegate = listView.itemAtIndex(index)
            if (delegate && delegate.modelData !== undefined)
                return delegate.modelData
        }
        const model = listView.model
        if (model && typeof model.get === "function") {
            const row = model.get(index)
            return row && row.modelData !== undefined ? row.modelData : row
        }
        return Array.isArray(model) ? model[index] : undefined
    }

    function keyForRow(index) {
        const row = rowAt(index)
        if (row === undefined || row === null)
            return ""
        const resolved = typeof keyResolver === "function"
                ? keyResolver(row, index)
                : (typeof row === "object" ? row[keyRole] : row)
        return resolved === undefined || resolved === null ? "" : String(resolved)
    }

    function setKey(value) {
        key = value === undefined || value === null ? "" : String(value)
    }

    function captureCurrent() {
        if (!listView || _restoring || !trackingCurrentChanges)
            return false
        const current = Number(listView.currentIndex)
        if (current < 0 || current >= rowCount())
            return false
        const currentKey = keyForRow(current)
        if (currentKey.length === 0)
            return false
        key = currentKey
        return true
    }

    function beginRebuild() {
        captureCurrent()
        trackingCurrentChanges = false
    }

    function restore() {
        if (!listView || key.length === 0)
            return false
        const count = rowCount()
        for (let index = 0; index < count; ++index) {
            if (keyForRow(index) !== key)
                continue
            _restoring = true
            listView.currentIndex = index
            if (typeof listView.positionViewAtIndex === "function")
                listView.positionViewAtIndex(index, ListView.Contain)
            _restoring = false
            restored(index)
            return true
        }
        _restoring = false
        return false
    }

    function endRebuild() {
        const didRestore = restore()
        trackingCurrentChanges = true
        return didRestore
    }
}
