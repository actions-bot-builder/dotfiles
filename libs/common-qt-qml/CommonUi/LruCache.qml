import QtQml

// Fixed-capacity least-recently-used cache for QML values. Entries are stored
// from least to most recently used; reads and replacements move a key to the
// end, and insertion evicts from the front until capacity is met.
QtObject {
    id: cache

    property int capacity: 0
    property int byteBudget: 0
    property var sizeFunction: null
    property var pinnedKeys: []
    property var _entries: []

    onCapacityChanged: {
        const normalized = Math.max(0, Math.floor(Number(capacity) || 0))
        if (capacity !== normalized) {
            capacity = normalized
            return
        }
        evictOverflow()
    }

    onByteBudgetChanged: {
        const normalized = Math.max(0, Math.floor(Number(byteBudget) || 0))
        if (byteBudget !== normalized) {
            byteBudget = normalized
            return
        }
        evictToBudget()
    }

    onSizeFunctionChanged: {
        evictToBudget()
    }

    onPinnedKeysChanged: {
        evictOverflow()
        evictToBudget()
    }

    function size() {
        return _entries.length
    }

    function isEmpty() {
        return _entries.length === 0
    }

    function setCapacity(value) {
        capacity = value
        return capacity
    }

    function setByteBudget(value) {
        byteBudget = value
        return byteBudget
    }

    function setSizeFunction(callback) {
        sizeFunction = typeof callback === "function" ? callback : null
        evictToBudget()
    }

    function hasSizeFunction() {
        return typeof sizeFunction === "function"
    }

    function bytesUsed() {
        if (!hasSizeFunction())
            return 0

        let total = 0
        for (let index = 0; index < _entries.length; ++index)
            total += entrySize(_entries[index])
        return total
    }

    function setPinnedKeys(keys) {
        pinnedKeys = keys && typeof keys.length === "number" ? keys.slice() : []
    }

    function _indexOf(key) {
        for (let index = 0; index < _entries.length; ++index) {
            if (sameKey(_entries[index].key, key))
                return index
        }
        return -1
    }

    function sameKey(left, right) {
        return left === right || (typeof left === "number" && typeof right === "number"
                                  && isNaN(left) && isNaN(right))
    }

    function contains(key) {
        return _indexOf(key) !== -1
    }

    // Reads a cached value without promoting it in the recency order.
    function peek(key) {
        const index = _indexOf(key)
        return index === -1 ? undefined : _entries[index].value
    }

    // Missing keys return undefined. A cached null remains a valid value and
    // can be distinguished from absence with contains(key).
    function get(key) {
        const index = _indexOf(key)
        if (index === -1)
            return undefined

        const next = _entries.slice()
        const entry = next.splice(index, 1)[0]
        next.push(entry)
        _entries = next
        return entry.value
    }

    function put(key, value) {
        if (capacity <= 0) {
            _entries = []
            return
        }

        const next = _entries.slice()
        const index = _indexOf(key)
        if (index !== -1)
            next.splice(index, 1)
        next.push({ key: key, value: value })
        _entries = next
        evictOverflow()
        evictToBudget()
    }

    function remove(key) {
        const index = _indexOf(key)
        if (index === -1)
            return
        const next = _entries.slice()
        next.splice(index, 1)
        _entries = next
    }

    function clear() {
        _entries = []
    }

    // Keys are returned from least to most recently used, matching
    // keysByRecency() in CommonQt.
    function keysByRecency() {
        const result = []
        for (let index = 0; index < _entries.length; ++index)
            result.push(_entries[index].key)
        return result
    }

    function removeIf(predicate) {
        if (typeof predicate !== "function")
            return
        const next = []
        for (let index = 0; index < _entries.length; ++index) {
            const entry = _entries[index]
            if (!predicate(entry.key))
                next.push(entry)
        }
        if (next.length !== _entries.length)
            _entries = next
    }

    function entrySize(entry) {
        const size = Number(sizeFunction(entry.key, entry.value))
        return Number.isFinite(size) ? Math.trunc(size) : 0
    }

    function isPinned(key) {
        for (let index = 0; index < pinnedKeys.length; ++index) {
            if (sameKey(pinnedKeys[index], key))
                return true
        }
        return false
    }

    function removeOldestUnpinned() {
        for (let index = 0; index < _entries.length; ++index) {
            if (!isPinned(_entries[index].key)) {
                const next = _entries.slice()
                next.splice(index, 1)
                _entries = next
                return true
            }
        }
        return false
    }

    function evictOverflow() {
        if (capacity <= 0) {
            _entries = []
            return
        }
        while (_entries.length > capacity && removeOldestUnpinned()) {
        }
    }

    function evictToBudget() {
        if (!hasSizeFunction() || byteBudget <= 0)
            return
        while (bytesUsed() > byteBudget && removeOldestUnpinned()) {
        }
    }
}
