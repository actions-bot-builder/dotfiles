import QtQuick
import QtTest

TestCase {
    id: testCase
    name: "NavigationHistory"

    function createHistory(maxEntries) {
        const component = Qt.createComponent(Qt.resolvedUrl("../CommonUi/NavigationHistory.qml"))
        compare(component.status, Component.Ready, component.errorString())
        const history = component.createObject(testCase, maxEntries === undefined
                                                       ? {} : { maxEntries: maxEntries })
        verify(history !== null, "NavigationHistory did not instantiate")
        return history
    }

    function test_recordBackForwardAndCurrentSignals() {
        const history = createHistory()
        const visited = []
        let changedCount = 0
        history.currentChanged.connect(entry => visited.push(entry))
        history.changed.connect(() => changedCount += 1)

        history.record("home")
        history.record("settings")
        history.record("details")
        compare(history.history, ["home", "settings", "details"])
        compare(history.currentIndex, 2)
        compare(history.currentEntry, "details")
        verify(!history.canGoForward)
        verify(history.canGoBack)

        compare(history.goBack(), "settings")
        verify(history.canGoForward)
        compare(history.goForward(), "details")
        compare(visited, ["home", "settings", "details", "settings", "details"])
        compare(changedCount, 5)
        history.destroy()
    }

    function test_duplicateEntriesAndForwardBranch() {
        const history = createHistory()
        history.setComparator((left, right) => left.id === right.id)
        history.record({ id: 1, label: "first" })
        history.record({ id: 1, label: "duplicate" })
        history.record({ id: 2, label: "second" })
        compare(history.history.length, 2)
        compare(history.currentEntry.label, "second")

        history.goBack()
        history.record({ id: 3, label: "replacement" })
        compare(history.history.map(entry => entry.id), [1, 3])
        compare(history.currentEntry.label, "replacement")
        verify(!history.canGoForward)
        history.destroy()
    }

    function test_maximumTrimsOldestAndKeepsCurrentOnRetainedEntry() {
        const history = createHistory(3)
        history.record("one")
        history.record("two")
        history.record("three")
        history.goBack()
        history.goBack()

        history.setMaxEntries(1)
        compare(history.history, ["three"])
        compare(history.currentIndex, 0)
        compare(history.currentEntry, "three")
        verify(!history.canGoBack)
        verify(!history.canGoForward)

        history.record("four")
        history.record("five")
        compare(history.history, ["five"])
        compare(history.currentEntry, "five")
        history.destroy()
    }

    function test_maxEntriesHasAOneEntryMinimum() {
        const history = createHistory(0)
        compare(history.maxEntries, 1)
        history.record("one")
        history.record("two")
        compare(history.history, ["two"])
        compare(history.currentEntry, "two")
        history.destroy()
    }

    function test_clearEmitsHistoryChangeAndResetsNavigation() {
        const history = createHistory()
        let currentNotifications = 0
        let changedCount = 0
        history.currentChanged.connect(() => currentNotifications += 1)
        history.changed.connect(() => changedCount += 1)
        history.record("page")
        history.clear()

        compare(history.history, [])
        compare(history.currentIndex, -1)
        compare(history.currentEntry, undefined)
        verify(!history.canGoBack)
        verify(!history.canGoForward)
        compare(changedCount, 2)
        compare(currentNotifications, 1)
        history.destroy()
    }
}
