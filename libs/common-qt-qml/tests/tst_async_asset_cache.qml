import QtQuick
import QtTest
import "../CommonUi"

TestCase {
    id: testCase
    name: "CommonUiAsyncAssetCache"

    Component {
        id: cacheComponent
        AsyncAssetCache {}
    }

    function createCache(properties) {
        const cache = cacheComponent.createObject(testCase, properties || {})
        verify(cache !== null, "could not create AsyncAssetCache")
        return cache
    }

    function test_deduplicatesRequestsCachesResultsAndDeliversCacheHits() {
        const requests = []
        const ready = []
        const cache = createCache({
            loader: function(key, success, failure) {
                requests.push({ key: key, success: success, failure: failure })
            },
            readyHandler: function(key, value) { ready.push([key, value]) }
        })

        cache.request("cover")
        cache.request("cover")
        tryVerify(function() { return requests.length === 1 })
        compare(cache.pendingCount, 1)
        verify(cache.isLoading("cover"))

        requests[0].success({ label: "Cover" })
        compare(cache.pendingCount, 0)
        verify(cache.contains("cover"))
        compare(cache.get("cover").label, "Cover")
        compare(ready.length, 1)

        cache.request("cover")
        compare(ready.length, 2)
        compare(requests.length, 1)
        cache.destroy()
    }

    function test_requestAllHonorsConcurrencyAndReportsFailures() {
        const requests = []
        const errors = []
        const cache = createCache({
            maxThreads: 1,
            loader: function(key, success, failure) {
                requests.push({ key: key, success: success, failure: failure })
            },
            errorHandler: function(key, error) { errors.push([key, error]) }
        })

        cache.requestAll(["one", "two"])
        tryCompare(cache, "pendingCount", 2)
        tryVerify(function() { return requests.length === 1 })
        compare(requests[0].key, "one")
        requests[0].success(1)
        tryVerify(function() { return requests.length === 2 })
        compare(requests[1].key, "two")
        requests[1].failure(new Error("decode failed"))
        compare(errors.length, 1)
        compare(errors[0][0], "two")
        compare(errors[0][1], "decode failed")
        compare(cache.pendingCount, 0)
        cache.destroy()
    }

    function test_invalidateAndClearDropStaleResultsWithoutBlockingReloads() {
        const requests = []
        const ready = []
        const cache = createCache({
            maxThreads: 2,
            loader: function(key, success, failure) {
                requests.push({ key: key, success: success, failure: failure })
            },
            readyHandler: function(key, value) { ready.push([key, value]) }
        })

        cache.request("stale")
        tryVerify(function() { return requests.length === 1 })
        cache.invalidate("stale")
        verify(!cache.isLoading("stale"))
        compare(cache.pendingCount, 0)
        requests[0].success("ignored")
        verify(!cache.contains("stale"))
        compare(ready.length, 0)

        cache.request("stale")
        tryVerify(function() { return requests.length === 2 })
        requests[1].success("fresh")
        compare(cache.get("stale"), "fresh")
        compare(ready.length, 1)

        cache.request("cleared")
        tryVerify(function() { return requests.length === 3 })
        cache.clear()
        requests[2].success("ignored after clear")
        verify(cache.isEmpty())
        compare(ready.length, 1)
        cache.destroy()
    }

    function test_insertSupersedesInFlightLoadWithoutReadyCallback() {
        const requests = []
        const ready = []
        const cache = createCache({
            loader: function(key, success, failure) {
                requests.push({ key: key, success: success })
            },
            readyHandler: function(key, value) { ready.push([key, value]) }
        })

        cache.request("external")
        tryVerify(function() { return requests.length === 1 })
        cache.insert("external", "provided")
        requests[0].success("late")
        compare(cache.get("external"), "provided")
        compare(ready.length, 0)
        cache.destroy()
    }

    function test_invalidateBeforeDeferredLoaderStartsReleasesItsSlot() {
        const requests = []
        const cache = createCache({
            maxThreads: 1,
            loader: function(key, success, failure) {
                requests.push({ key: key, success: success })
            }
        })

        cache.request("cancel-before-start")
        cache.invalidate("cancel-before-start")
        verify(!cache.isLoading("cancel-before-start"))
        compare(cache.pendingCount, 0)

        cache.request("next")
        tryVerify(function() { return requests.length === 1 })
        compare(requests[0].key, "next")
        requests[0].success("loaded")
        compare(cache.get("next"), "loaded")
        compare(cache.pendingCount, 0)
        cache.destroy()
    }

    function test_zeroCapacityDeliversEveryResultWithoutStoringIt() {
        const requests = []
        const ready = []
        const cache = createCache({
            capacity: 0,
            loader: function(key, success, failure) {
                requests.push({ key: key, success: success })
            },
            readyHandler: function(key, value) { ready.push([key, value]) }
        })

        cache.request("unbounded")
        tryVerify(function() { return requests.length === 1 })
        requests[0].success("first")
        compare(ready.length, 1)
        compare(ready[0][1], "first")
        compare(cache.size(), 0)

        // Without storage the next request is a real load, not a cache hit.
        cache.request("unbounded")
        tryVerify(function() { return requests.length === 2 })
        compare(ready.length, 1)
        cache.destroy()
    }

    function test_getAndPeekNeverStartALoad() {
        const requests = []
        const cache = createCache({
            loader: function(key, success, failure) {
                requests.push(key)
                success("value:" + key)
            }
        })

        compare(cache.get("missing"), undefined)
        compare(cache.peek("missing"), undefined)
        verify(!cache.isLoading("missing"))
        compare(cache.pendingCount, 0)
        compare(requests.length, 0)
        cache.destroy()
    }
}
