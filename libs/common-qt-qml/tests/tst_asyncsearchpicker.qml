pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls as QQC
import QtQuick.Window
import QtTest

TestCase {
    id: testCase
    name: "CommonUiAsyncSearchPicker"

    function createPicker(properties) {
        const component = Qt.createComponent(Qt.resolvedUrl("../CommonUi/AsyncSearchPicker.qml"))
        verify(component.status === Component.Ready,
               component.errorString())
        const picker = component.createObject(host.contentItem,
                                              Object.assign({ width: 380, height: 300 }, properties || {}))
        verify(picker !== null, "async picker did not instantiate")
        return picker
    }

    function createSearchablePicker(properties) {
        const component = Qt.createComponent(Qt.resolvedUrl("../CommonUi/SearchableItemPicker.qml"))
        verify(component.status === Component.Ready,
               component.errorString())
        const picker = component.createObject(host.contentItem,
                                              Object.assign({ visible: false }, properties || {}))
        verify(picker !== null, "searchable picker did not instantiate")
        return picker
    }

    function test_searchDebouncesAndEmptyQueryClearsBuiltInResults() {
        const queries = []
        const picker = createPicker({
            debounceInterval: 25,
            queryHandler: function(query, done) {
                queries.push(query)
                done([{ key: "fox", title: "Fox" }], "")
            }
        })

        picker["searchField"].text = "  fox  "
        wait(60)
        compare(queries.join(","), "fox")
        compare(picker["resultCount"], 1)
        compare(picker["selectedKey"], "fox")

        picker["searchField"].text = ""
        wait(60)
        compare(picker["resultCount"], 0)
        compare(picker["statusText"], "")
        picker.destroy()
    }

    function test_supersededAsyncResultsAreIgnored() {
        const callbacks = []
        const picker = createPicker({
            queryHandler: function(query, done) { callbacks.push({ query: query, done: done }) }
        })

        picker["searchFor"]("old")
        picker["searchFor"]("new")
        callbacks[1].done([{ key: "new", title: "Newest" }], "")
        callbacks[0].done([{ key: "old", title: "Stale" }], "")

        compare(picker["resultCount"], 1)
        compare(picker["selectedKey"], "new")
        compare(picker["currentItem"].title, "Newest")
        picker.destroy()
    }

    function test_clearInvalidatesPendingRequestAndPromiseQueriesResolve() {
        let pending
        const picker = createPicker({
            queryHandler: function(query, done) { pending = done }
        })

        picker["searchFor"]("pending")
        picker["clearResults"]()
        pending([{ key: "stale", title: "Stale result" }], "")
        compare(picker["resultCount"], 0)
        compare(picker["currentRow"], -1)
        picker.destroy()

        const promisedPicker = createPicker({
            queryHandler: function(query) {
                return Promise.resolve([{ key: query, title: query }])
            }
        })
        promisedPicker["searchFor"]("promise")
        tryCompare(promisedPicker, "resultCount", 1)
        compare(promisedPicker["selectedKey"], "promise")
        promisedPicker.destroy()
    }

    function test_preferredSelectionAppendAndThumbnailCallbacks() {
        const requestedKeys = []
        const picker = createPicker({
            keyRole: "id",
            titleRole: "name",
            thumbnailRequest: function(item, key) { requestedKeys.push(key) }
        })
        picker["setPreferredKey"]("two")
        picker["setResults"]([
            { id: "one", name: "One" },
            { id: "two", name: "Two" }
        ])

        compare(picker["currentRow"], 1)
        compare(picker["selectedKey"], "two")
        const icon = Qt.resolvedUrl("../CommonUi/icons/refresh.svg")
        verify(picker["applyThumbnail"]("TWO", icon))
        compare(picker["thumbnailFor"]("two"), icon)

        picker["appendResults"]([{ id: "three", name: "Three" }])
        compare(picker["resultCount"], 3)
        compare(picker["currentRow"], 1)
        compare(picker["selectedKey"], "two")
        compare(requestedKeys.join(","), "one,two,three")
        picker.destroy()
    }

    function test_externalSearchSourcesDriveOneResultList() {
        const queries = []
        const picker = createPicker({
            debounceInterval: 15,
            queryHandler: function(query, done) {
                queries.push(query)
                done([{ key: query || "empty", title: query || "Empty query" }], "")
            }
        })

        verify(picker["addSearchSource"](host.externalSearch))
        verify(!picker["searchField"].visible)
        compare(picker["activeSearchSource"], host.externalSearch)
        host.externalSearch.text = "external term"
        wait(50)

        compare(queries.join(","), "external term")
        compare(picker["selectedKey"], "external term")
        verify(picker["setActiveSearchSource"](picker["searchField"]))
        picker.destroy()
    }

    function test_selectionAndActivationCallbacksFollowRowSelection() {
        const selected = []
        const activated = []
        const picker = createPicker({
            selectionHandler: function(item) { selected.push(item ? item.key : "") },
            activatedHandler: function(item) { activated.push(item ? item.key : "") }
        })

        picker["setResults"]([
            { key: "first", title: "First" },
            { key: "second", title: "Second" }
        ])
        picker["setCurrentRow"](1)
        verify(picker["activateCurrent"]())
        compare(picker["selectedKey"], "second")
        compare(selected[selected.length - 1], "second")
        compare(activated.join(","), "second")
        picker.destroy()
    }

    function test_pickerKeyboardNavigationAndActivationUseCurrentRow() {
        const activated = []
        const picker = createPicker({
            focusListOnSearchNavigation: false,
            activatedHandler: function(item) { activated.push(item.key) }
        })
        picker["setResults"]([
            { key: "first", title: "First" },
            { key: "second", title: "Second" }
        ])

        const down = { key: Qt.Key_Down, text: "", modifiers: Qt.NoModifier, accepted: false }
        verify(picker["handleListKey"](down))
        compare(picker["currentRow"], 1)
        verify(down.accepted)

        const enter = { key: Qt.Key_Return, text: "\n", modifiers: Qt.NoModifier, accepted: false }
        verify(picker["handleListKey"](enter))
        compare(activated.join(","), "second")
        verify(enter.accepted)

        picker.destroy()
    }

    function test_searchKeyEnterFlushesQueryAndTabPreservesInlineCompletion() {
        const queries = []
        const activated = []
        const picker = createPicker({
            queryHandler: function(query, done) {
                queries.push(query)
                done([{ key: "match", title: "Match" }], "")
            },
            activatedHandler: function(item) { activated.push(item.key) }
        })
        picker["searchField"].text = "match"

        const enter = { key: Qt.Key_Return, text: "\n", modifiers: Qt.NoModifier, accepted: false }
        verify(picker["handleSearchKey"](picker["searchField"], enter))
        compare(queries.join(","), "match")
        compare(activated.join(","), "match")

        picker["inlineCompleter"] = { ghostText: " completion" }
        const tab = { key: Qt.Key_Tab, text: "\t", modifiers: Qt.NoModifier, accepted: false }
        verify(!picker["handleSearchKey"](picker["searchField"], tab))
        verify(!tab.accepted)
        picker.destroy()
    }

    function test_busyEmptyAndErrorStatuses() {
        let finishQuery
        const picker = createPicker({
            busyText: "Searching…",
            emptyText: "Nothing found.",
            queryHandler: function(query, done) { finishQuery = done }
        })

        picker["searchFor"]("slow")
        compare(picker["statusText"], "Searching…")
        finishQuery([], "Network unavailable")
        compare(picker["statusText"], "Network unavailable")

        picker["searchFor"]("empty")
        finishQuery([], "")
        compare(picker["statusText"], "Nothing found.")
        picker.destroy()
    }

    function test_searchablePickerFiltersDebouncedAndEnterSelectsFirstMatch() {
        const inspectedQueries = []
        const picker = createSearchablePicker({
            debounceInterval: 20,
            items: [
                { key: "a", title: "Alpha" },
                { key: "b", title: "Beta" },
                { key: "g", title: "Gamma" }
            ],
            filterPredicate: function(item, query) {
                inspectedQueries.push(query)
                return item.title.toLocaleLowerCase().indexOf(query.trim().toLocaleLowerCase()) >= 0
            }
        })

        compare(picker["filteredItems"].length, 3)
        picker["searchField"].text = "  ga"
        wait(45)
        compare(picker["filteredItems"].length, 1)
        compare(picker["filteredItems"][0].key, "g")
        compare(inspectedQueries[inspectedQueries.length - 1], "  ga")

        picker["handleSearchAccepted"]()
        compare(picker["selectedKey"], "g")
        compare(picker["selectedItem"].title, "Gamma")
        picker.destroy()
    }

    function test_searchablePickerSelectsCurrentOrFirstAndSupportsCustomKeys() {
        const picker = createSearchablePicker({
            items: [{ id: "one", label: "One" }, { id: "two", label: "Two" }],
            titleRole: "label",
            keyExtractor: function(item) { return item.id },
            filterPredicate: function(item, query) {
                return item.label.toLocaleLowerCase().indexOf(query.trim().toLocaleLowerCase()) >= 0
            }
        })

        picker["setCurrentRow"](1)
        verify(picker["commitCurrent"]())
        compare(picker["selectedKey"], "two")

        picker["searchField"].text = "missing"
        picker["refilter"]("missing")
        compare(picker["filteredItems"].length, 0)
        picker["searchField"].text = ""
        picker["handleSearchAccepted"]()
        compare(picker["selectedKey"], "one")
        picker.destroy()
    }

    Component {
        id: hostComponent

        Window {
            id: hostWindow
            width: 420
            height: 340
            visible: true

            QQC.TextField {
                id: externalSearch
                width: 280
                height: 32
            }

            property alias externalSearch: externalSearch
        }
    }

    property var host

    function init() {
        host = hostComponent.createObject(testCase)
        verify(host !== null)
        tryVerify(() => host.active)
    }

    function cleanup() {
        if (host)
            host.destroy()
        host = null
    }
}
