pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Window
import QtTest
import CommonUi

TestCase {
    id: testCase
    name: "CommonUiSearchListController"

    function createHost(debounceMs) {
        const host = hostComponent.createObject(testCase, { initialDebounceMs: debounceMs || 0 })
        verify(host !== null, "search/list fixture did not instantiate")
        tryVerify(() => host.active)
        wait(30)
        return host
    }

    function test_searchNavigationSelectsFirstRowAndMovesFocus() {
        const host = createHost(0)
        host.searchField.forceActiveFocus()

        keyClick(Qt.Key_Down)

        compare(host.results.currentIndex, 0)
        compare(host.controller.selectedIndices.join(","), "0")
        verify(host.results.activeFocus)
        host.destroy()
    }

    function test_enterFlushesPendingSearchBeforeActivating() {
        const host = createHost(1000)
        const activated = []
        const flushed = []
        host.controller.activated.connect((index, data) => activated.push({ index, data }))
        host.controller.searchFlushed.connect(() => flushed.push(true))
        host.searchField.forceActiveFocus()
        tryVerify(() => host.searchField.activeFocus)
        host.searchField.text = "needle"

        keyClick(Qt.Key_Return)

        compare(host.queuedQueries.length, 1)
        compare(host.queuedQueries[0], "needle")
        compare(flushed.length, 1)
        compare(activated.length, 1)
        compare(activated[0].index, 0)
        compare(activated[0].data, "alpha")
        host.destroy()
    }

    function test_listNavigationExtendsShiftSelectionAndReturnsToSearch() {
        const host = createHost(0)
        host.searchField.forceActiveFocus()
        keyClick(Qt.Key_Down)

        keyClick(Qt.Key_Down, Qt.ShiftModifier)
        keyClick(Qt.Key_Down, Qt.ShiftModifier)

        compare(host.results.currentIndex, 2)
        compare(host.controller.selectedIndices.join(","), "0,1,2")

        keyClick(Qt.Key_Up)
        keyClick(Qt.Key_Up)
        keyClick(Qt.Key_Up)
        compare(host.searchField.activeFocus, true)
        compare(host.searchFocusedCount, 1)
        host.destroy()
    }

    function test_typingInListForwardsTextToTheActiveSearchField() {
        const host = createHost(0)
        host.results.forceActiveFocus()
        tryVerify(() => host.results.activeFocus)

        keyClick(Qt.Key_A)

        compare(host.searchField.text, "a")
        verify(host.searchField.activeFocus)
        host.destroy()
    }

    function test_enterActivatesTheCurrentListRow() {
        const host = createHost(0)
        const activated = []
        host.controller.activated.connect((index, data) => activated.push({ index, data }))
        host.results.currentIndex = 2
        host.results.forceActiveFocus()
        tryVerify(() => host.results.activeFocus)

        keyClick(Qt.Key_Return)

        compare(activated.length, 1)
        compare(activated[0].index, 2)
        compare(activated[0].data, "gamma")
        host.destroy()
    }

    Component {
        id: hostComponent

        Window {
            id: host

            property int initialDebounceMs: 0
            property var queuedQueries: []
            property int searchFocusedCount: 0

            width: 360
            height: 180
            visible: true

            SearchField {
                id: search

                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                debounceMs: host.initialDebounceMs
                Keys.onPressed: event => controller.handleSearchKey(event)
                onSearchQueued: query => host.queuedQueries.push(query)
            }

            ListView {
                id: results

                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: search.bottom
                anchors.bottom: parent.bottom
                model: ["alpha", "beta", "gamma"]
                currentIndex: -1
                keyNavigationEnabled: false
                Keys.onPressed: event => controller.handleListKey(event)

                delegate: Rectangle {
                    required property var modelData
                    required property int index
                    width: host.results.width
                    height: 28
                    color: host.results.currentIndex === index ? Theme.selection : "transparent"

                    Text {
                        anchors.fill: parent
                        text: String(parent.modelData)
                        color: Theme.text
                        verticalAlignment: Text.AlignVCenter
                    }
                }
            }

            SearchListController {
                id: controller

                searchField: search
                listView: results
                onSearchFocused: host.searchFocusedCount += 1
            }

            property alias searchField: search
            property alias results: results
            property alias controller: controller
        }
    }
}
