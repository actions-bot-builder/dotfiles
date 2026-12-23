pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Window
import QtTest
import CommonUi

TestCase {
    id: testCase
    name: "CommonUiFocusControllers"

    function createFocusHost() {
        const host = focusHost.createObject(testCase)
        verify(host !== null)
        tryVerify(() => host.active)
        return host
    }

    function createPanelHost() {
        const host = panelHost.createObject(testCase)
        verify(host !== null)
        tryVerify(() => host.active)
        return host
    }

    function test_focusNavigatorTracksSourceAndRoutesListKeys() {
        const host = createFocusHost()
        host.filterField.forceActiveFocus()
        tryVerify(() => host.filterField.activeFocus)
        host.navigator.noteFocus(host.filterField)
        keyClick(Qt.Key_Down)
        tryVerify(() => host.results.activeFocus)

        host.results.currentIndex = 0
        keyClick(Qt.Key_Up)
        verify(host.filterField.activeFocus)

        host.results.forceActiveFocus()
        keyClick(Qt.Key_B)
        compare(host.searchField.text, "b")
        verify(host.searchField.activeFocus)

        host.results.forceActiveFocus()
        tryVerify(() => host.results.activeFocus)
        keyClick(Qt.Key_Tab)
        tryVerify(() => host.searchField.activeFocus)
        host.destroy()
    }

    function test_panelFocusCyclesAndActivatesConfiguredPanels() {
        const host = createPanelHost()
        const activated = []
        const submitted = []
        host.controller.panelActivated.connect(view => activated.push(view))
        host.controller.searchSubmitted.connect(() => submitted.push(true))

        host.searchField.forceActiveFocus()
        tryVerify(() => host.searchField.activeFocus)
        keyClick(Qt.Key_Down)
        tryVerify(() => host.firstPanel.activeFocus)
        compare(host.firstPanel.currentIndex, 0)
        keyClick(Qt.Key_Return)
        compare(activated.length, 1)
        compare(activated[0], host.firstPanel)

        keyClick(Qt.Key_Tab)
        tryVerify(() => host.secondPanel.activeFocus)
        keyClick(Qt.Key_Return)
        compare(activated.length, 1)

        keyClick(Qt.Key_Tab)
        tryVerify(() => host.searchField.activeFocus)
        keyClick(Qt.Key_Return)
        compare(submitted.length, 1)
        host.destroy()
    }

    function test_typingInPanelTargetsConfiguredSearchField() {
        const host = createPanelHost()
        host.controller.setTypeTarget(host.searchField)
        host.secondPanel.forceActiveFocus()
        tryVerify(() => host.secondPanel.activeFocus)

        keyClick(Qt.Key_C)

        compare(host.searchField.text, "c")
        verify(host.searchField.activeFocus)
        host.destroy()
    }

    Component {
        id: focusHost

        Window {
            id: host

            width: 400
            height: 220
            visible: true

            SearchField {
                id: searchField
                anchors.left: parent.left
                anchors.right: parent.right
                Keys.onPressed: event => navigator.handleSourceKey(searchField, event)
            }

            TextField {
                id: filterField
                anchors.left: parent.left
                anchors.top: searchField.bottom
                width: 120
                text: "filter"
                Keys.onPressed: event => navigator.handleSourceKey(filterField, event)
            }

            ListView {
                id: results
                anchors.left: filterField.right
                anchors.right: parent.right
                anchors.top: searchField.bottom
                anchors.bottom: parent.bottom
                model: ["alpha", "beta"]
                currentIndex: -1
                Keys.onPressed: event => navigator.handleListKey(event)

                delegate: Text {
                    required property var modelData
                    width: results.width
                    height: 28
                    text: String(modelData)
                    color: Theme.text
                }
            }

            FocusNavigator {
                id: navigator
                search: searchField
                listView: results
                Component.onCompleted: addFocusSource(filterField)
            }

            property alias searchField: searchField
            property alias filterField: filterField
            property alias results: results
            property alias navigator: navigator
        }
    }

    Component {
        id: panelHost

        Window {
            id: host

            width: 400
            height: 220
            visible: true

            SearchField {
                id: searchField
                anchors.left: parent.left
                anchors.right: parent.right
                Keys.onPressed: event => controller.handleKey(searchField, event)
            }

            ListView {
                id: firstPanel
                anchors.left: parent.left
                anchors.top: searchField.bottom
                width: parent.width / 2
                height: parent.height - searchField.height
                model: ["first"]
                currentIndex: -1
                Keys.onPressed: event => controller.handleKey(firstPanel, event)
                delegate: Text { required property var modelData; text: String(modelData); height: 28 }
            }

            ListView {
                id: secondPanel
                anchors.left: firstPanel.right
                anchors.right: parent.right
                anchors.top: searchField.bottom
                height: parent.height - searchField.height
                model: ["second"]
                currentIndex: -1
                Keys.onPressed: event => controller.handleKey(secondPanel, event)
                delegate: Text { required property var modelData; text: String(modelData); height: 28 }
            }

            PanelFocusController {
                id: controller
                Component.onCompleted: {
                    addSearchSource(searchField)
                    addPanel(firstPanel, true)
                    addPanel(secondPanel, false)
                }
            }

            property alias searchField: searchField
            property alias firstPanel: firstPanel
            property alias secondPanel: secondPanel
            property alias controller: controller
        }
    }
}
