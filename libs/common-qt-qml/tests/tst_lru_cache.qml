import QtQuick
import QtTest
import "../CommonUi"

TestCase {
    id: testCase
    name: "CommonUiLruCache"

    Component {
        id: cacheComponent
        LruCache {}
    }

    function createCache(capacity) {
        const properties = capacity === undefined ? {} : { capacity: capacity }
        const cache = cacheComponent.createObject(testCase, properties)
        verify(cache !== null, "could not create LruCache")
        return cache
    }

    function test_defaultCacheStartsEmptyWithZeroCapacity() {
        const cache = createCache()
        compare(cache.capacity, 0)
        compare(cache.size(), 0)
        verify(cache.isEmpty())
        verify(JSON.stringify(cache.keysByRecency()) === "[]")
        cache.destroy()
    }

    function test_nonPositiveCapacityDisablesStorageAndClearsExistingEntries() {
        const cache = createCache(-3)
        compare(cache.capacity, 0)
        cache.put("ignored", 1)
        verify(!cache.contains("ignored"))
        compare(cache.get("ignored"), undefined)

        cache.setCapacity(1)
        cache.put("kept", 2)
        compare(cache.size(), 1)
        cache.setCapacity(-8)
        compare(cache.capacity, 0)
        verify(cache.isEmpty())
        cache.put("still ignored", 3)
        verify(!cache.contains("still ignored"))
        cache.destroy()
    }

    function test_getRefreshesRecencyAndPutEvictsLeastRecentlyUsed() {
        const cache = createCache(2)
        cache.put("a", 1)
        cache.put("b", 2)
        verify(JSON.stringify(cache.keysByRecency()) === JSON.stringify(["a", "b"]))

        compare(cache.get("a"), 1)
        verify(JSON.stringify(cache.keysByRecency()) === JSON.stringify(["b", "a"]))
        compare(cache.get("missing"), undefined)
        verify(JSON.stringify(cache.keysByRecency()) === JSON.stringify(["b", "a"]))

        cache.put("c", 3)
        verify(!cache.contains("b"))
        verify(cache.contains("a"))
        verify(cache.contains("c"))
        compare(cache.size(), 2)
        verify(JSON.stringify(cache.keysByRecency()) === JSON.stringify(["a", "c"]))
        cache.destroy()
    }

    function test_replacingAKeyUpdatesItsValueAndMakesItMostRecent() {
        const cache = createCache(2)
        cache.put("a", 1)
        cache.put("b", 2)
        compare(cache.get("a"), 1)
        cache.put("b", 20)

        compare(cache.size(), 2)
        verify(JSON.stringify(cache.keysByRecency()) === JSON.stringify(["a", "b"]))
        compare(cache.get("b"), 20)
        cache.put("c", 3)
        verify(!cache.contains("a"))
        verify(cache.contains("b"))
        cache.destroy()
    }

    function test_capacityReductionEvictsOldestEntriesAndNegativeClampsToZero() {
        const cache = createCache(4)
        cache.put("a", 1)
        cache.put("b", 2)
        cache.put("c", 3)
        cache.get("a")
        cache.setCapacity(2)
        compare(cache.capacity, 2)
        verify(JSON.stringify(cache.keysByRecency()) === JSON.stringify(["c", "a"]))
        verify(!cache.contains("b"))

        cache.setCapacity(-1)
        compare(cache.capacity, 0)
        verify(cache.isEmpty())
        cache.destroy()
    }

    function test_removeClearAndSizeKeepRecencyIndexConsistent() {
        const cache = createCache(3)
        cache.put("a", 1)
        cache.put("b", 2)
        cache.put("c", 3)
        cache.remove("b")
        verify(!cache.contains("b"))
        compare(cache.size(), 2)
        verify(JSON.stringify(cache.keysByRecency()) === JSON.stringify(["a", "c"]))
        cache.remove("missing")
        cache.put("d", 4)
        verify(JSON.stringify(cache.keysByRecency()) === JSON.stringify(["a", "c", "d"]))

        cache.clear()
        verify(cache.isEmpty())
        compare(cache.size(), 0)
        verify(JSON.stringify(cache.keysByRecency()) === "[]")
        cache.destroy()
    }

    function test_nullObjectsAndNanKeysAreDistinguishableAndRetrievable() {
        const cache = createCache(4)
        const objectValue = { title: "kept by reference" }
        const objectKey = { id: 1 }
        cache.put("null", null)
        cache.put("object", objectValue)
        cache.put(objectKey, "identity key")
        cache.put(NaN, "not-a-number")

        verify(cache.contains("null"))
        compare(cache.get("null"), null)
        compare(cache.get("object"), objectValue)
        compare(cache.get(objectKey), "identity key")
        verify(!cache.contains({ id: 1 }))
        compare(cache.get(NaN), "not-a-number")
        cache.destroy()
    }

    function test_keysByRecencyReturnsAnIndependentArray() {
        const cache = createCache(2)
        cache.put("a", 1)
        cache.put("b", 2)
        const keys = cache.keysByRecency()
        keys.reverse()
        verify(JSON.stringify(cache.keysByRecency()) === JSON.stringify(["a", "b"]))
        cache.destroy()
    }

    function test_peekDoesNotRefreshRecencyAndRemoveIfKeepsIndexesConsistent() {
        const cache = createCache(3)
        cache.put("a", 1)
        cache.put("b", 2)
        cache.put("c", 3)

        compare(cache.peek("a"), 1)
        compare(cache.peek("missing"), undefined)
        verify(JSON.stringify(cache.keysByRecency()) === JSON.stringify(["a", "b", "c"]))

        cache.removeIf(function(key) { return key !== "b" })
        verify(JSON.stringify(cache.keysByRecency()) === JSON.stringify(["b"]))
        compare(cache.size(), 1)
        cache.destroy()
    }

    function test_byteBudgetEvictsLeastRecentUnpinnedEntriesAndKeepsPinnedValues() {
        const cache = createCache(4)
        cache.setSizeFunction(function(key, value) { return value.bytes })
        cache.setByteBudget(5)
        cache.put("a", { bytes: 2 })
        cache.put("b", { bytes: 2 })
        cache.put("c", { bytes: 2 })

        verify(!cache.contains("a"))
        verify(cache.contains("b"))
        verify(cache.contains("c"))
        compare(cache.bytesUsed(), 4)

        cache.setPinnedKeys(["b", "c"])
        cache.setByteBudget(1)
        verify(cache.contains("b"))
        verify(cache.contains("c"))
        compare(cache.bytesUsed(), 4)

        cache.setPinnedKeys(["b"])
        verify(cache.contains("b"))
        verify(!cache.contains("c"))
        compare(cache.bytesUsed(), 2)
        cache.destroy()
    }
}
