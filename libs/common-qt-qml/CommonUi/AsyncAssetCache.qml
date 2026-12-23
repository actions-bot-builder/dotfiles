import QtQml

// QML-value counterpart to AsyncAssetCache<Key, Value>. The host supplies a
// loader that returns a Promise or calls one of the completion callbacks. QML
// cannot move an arbitrary JavaScript closure and value onto a worker thread;
// the loader owns its asynchronous I/O or native worker hand-off.
QtObject {
    id: control

    property int capacity: 100
    property int maxThreads: 2
    property var loader: null
    property var readyHandler: null
    property var errorHandler: null
    property var _queuedRequests: []
    property var _activeRequests: []
    property int _nextToken: 0

    readonly property int pendingCount: countPending()

    onMaxThreadsChanged: {
        const normalized = Math.max(1, Math.floor(Number(maxThreads) || 1))
        if (maxThreads !== normalized) {
            maxThreads = normalized
            return
        }
        pumpQueue()
    }

    property LruCache valueCache: LruCache {
        capacity: control.capacity
    }

    function setCapacity(value) {
        capacity = value
        return capacity
    }

    function setByteBudget(bytes) {
        valueCache.setByteBudget(bytes)
    }

    function byteBudget() {
        return valueCache.byteBudget
    }

    function bytesUsed() {
        return valueCache.bytesUsed()
    }

    function setSizeFunction(sizeOf) {
        valueCache.setSizeFunction(sizeOf)
    }

    function setPinnedKeys(keys) {
        valueCache.setPinnedKeys(keys)
    }

    function size() {
        return valueCache.size()
    }

    function isEmpty() {
        return valueCache.isEmpty()
    }

    function contains(key) {
        return valueCache.contains(key)
    }

    function get(key) {
        return valueCache.get(key)
    }

    function peek(key) {
        return valueCache.peek(key)
    }

    function isLoading(key) {
        for (let index = 0; index < _activeRequests.length; ++index) {
            const request = _activeRequests[index]
            if (!request.stale && sameKey(request.key, key))
                return true
        }
        for (let index = 0; index < _queuedRequests.length; ++index) {
            const request = _queuedRequests[index]
            if (!request.stale && sameKey(request.key, key))
                return true
        }
        return false
    }

    function request(key) {
        if (isLoading(key) || typeof loader !== "function")
            return

        if (valueCache.contains(key)) {
            deliverReady(key, valueCache.get(key))
            return
        }

        _nextToken += 1
        const next = _queuedRequests.slice()
        next.push({ key: key, token: _nextToken, stale: false })
        _queuedRequests = next
        pumpQueue()
    }

    function requestAll(keys) {
        const items = keys && typeof keys.length === "number" ? keys : []
        for (let index = 0; index < items.length; ++index)
            request(items[index])
    }

    function insert(key, value) {
        supersede(key)
        valueCache.put(key, value)
    }

    function invalidate(key) {
        supersede(key)
        valueCache.remove(key)
    }

    function clear() {
        const active = _activeRequests.slice()
        for (let index = 0; index < active.length; ++index)
            active[index].stale = true
        _activeRequests = active
        _queuedRequests = []
        valueCache.clear()
    }

    function setReadyHandler(handler) {
        readyHandler = typeof handler === "function" ? handler : null
    }

    function setErrorHandler(handler) {
        errorHandler = typeof handler === "function" ? handler : null
    }

    function countPending() {
        let count = 0
        for (let index = 0; index < _activeRequests.length; ++index) {
            if (!_activeRequests[index].stale)
                ++count
        }
        for (let index = 0; index < _queuedRequests.length; ++index) {
            if (!_queuedRequests[index].stale)
                ++count
        }
        return count
    }

    function sameKey(left, right) {
        return left === right || (typeof left === "number" && typeof right === "number"
                                  && isNaN(left) && isNaN(right))
    }

    function supersede(key) {
        const active = _activeRequests.slice()
        for (let index = 0; index < active.length; ++index) {
            if (sameKey(active[index].key, key))
                active[index].stale = true
        }
        _activeRequests = active

        const queued = []
        for (let index = 0; index < _queuedRequests.length; ++index) {
            if (!sameKey(_queuedRequests[index].key, key))
                queued.push(_queuedRequests[index])
        }
        _queuedRequests = queued
        pumpQueue()
    }

    function pumpQueue() {
        const queued = _queuedRequests.slice()
        const active = _activeRequests.slice()
        while (active.length < maxThreads && queued.length > 0) {
            const request = queued.shift()
            if (request.stale)
                continue
            request.started = false
            active.push(request)
            Qt.callLater(function() { startRequest(request) })
        }
        _queuedRequests = queued
        _activeRequests = active
    }

    function startRequest(request) {
        if (request.stale) {
            finishRequest(request, false, undefined, "")
            return
        }
        request.started = true

        let settled = false
        const succeed = function(value) {
            if (settled)
                return
            settled = true
            finishRequest(request, true, value, "")
        }
        const fail = function(error) {
            if (settled)
                return
            settled = true
            const message = error && error.message !== undefined
                          ? String(error.message) : String(error)
            finishRequest(request, false, undefined, message)
        }

        try {
            const result = loader(request.key, succeed, fail)
            if (result && typeof result.then === "function")
                result.then(succeed).catch(fail)
            else if (result !== undefined)
                succeed(result)
        } catch (error) {
            fail(error)
        }
    }

    function finishRequest(request, succeeded, value, error) {
        let active = _activeRequests.slice()
        let index = -1
        for (let i = 0; i < active.length; ++i) {
            if (active[i].token === request.token) {
                index = i
                break
            }
        }
        if (index === -1)
            return
        const stale = active[index].stale
        active.splice(index, 1)
        _activeRequests = active

        if (!stale) {
            if (succeeded) {
                if (capacity <= 0) {
                    deliverReady(request.key, value)
                } else {
                    valueCache.put(request.key, value)
                    if (valueCache.contains(request.key))
                        deliverReady(request.key, valueCache.peek(request.key))
                }
            } else {
                deliverError(request.key, error)
            }
        }

        Qt.callLater(pumpQueue)
    }

    function deliverReady(key, value) {
        assetReady(key, value)
        if (typeof readyHandler === "function")
            readyHandler(key, value)
    }

    function deliverError(key, message) {
        assetError(key, message)
        if (typeof errorHandler === "function")
            errorHandler(key, message)
    }

    signal assetReady(var key, var value)
    signal assetError(var key, string message)
}
