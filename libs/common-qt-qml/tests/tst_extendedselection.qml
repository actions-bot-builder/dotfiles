pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Window
import QtTest
import CommonUi

TestCase {
    id: testCase
    name: "CommonUiExtendedSelection"

    function createHost() {
        const host = hostComponent.createObject(testCase)
        verify(host !== null)
        tryVerify(() => host.active)
        return host
    }

    function test_selectionKeysResolveAcrossModelReorder() {
        const host = createHost()
        verify(host.selection.setSelectedKeys(["gamma"]))
        compare(host.selection.selectedIndices.join(","), "2")
        compare(host.results.currentIndex, 2)

        host.rows = [
            { key: "gamma", label: "Gamma" },
            { key: "beta", label: "Beta" },
            { key: "alpha", label: "Alpha" }
        ]

        compare(host.selection.selectedKeys.join(","), "gamma")
        compare(host.selection.selectedIndices.join(","), "0")
        compare(host.results.currentIndex, 0)
        host.destroy()
    }

    function test_controlTogglesAndShiftSelectsAnAnchorRange() {
        const host = createHost()
        verify(host.selection.selectIndex(0, Qt.NoModifier))
        verify(host.selection.selectIndex(2, Qt.ControlModifier))
        compare(host.selection.selectedKeys.join(","), "alpha,gamma")

        verify(host.selection.selectIndex(2, Qt.ControlModifier))
        compare(host.selection.selectedKeys.join(","), "alpha")
        verify(host.selection.selectIndex(0, Qt.ControlModifier))
        compare(host.selection.selectedKeys.length, 0)

        verify(host.selection.selectIndex(2, Qt.ShiftModifier))
        compare(host.selection.selectedKeys.join(","), "alpha,beta,gamma")
        compare(host.selection.selectedIndices.join(","), "0,1,2")
        host.destroy()
    }

    function test_missingKeysStayInStateAndClearResetsView() {
        const host = createHost()
        verify(host.selection.setSelectedKeys(["alpha", "removed"]))
        compare(host.selection.selectedKeys.join(","), "alpha,removed")
        compare(host.selection.selectedIndices.join(","), "0")

        verify(host.selection.clear())
        compare(host.selection.selectedKeys.length, 0)
        compare(host.results.currentIndex, -1)
        host.destroy()
    }

    function test_selectionSurvivesMutableListModelRebuild() {
        const host = mutableModelHost.createObject(testCase)
        verify(host !== null)
        tryVerify(() => host.active)
        compare(host.selection.rowCount(), 3)
        compare(host.selection.keyAt(2), "gamma")
        verify(host.selection.setSelectedKeys(["gamma"]))
        compare(host.results.currentIndex, 2)

        host.rows.clear()
        host.rows.append({ key: "gamma", label: "Gamma" })
        host.rows.append({ key: "beta", label: "Beta" })
        host.rows.append({ key: "alpha", label: "Alpha" })

        compare(host.selection.selectedIndices.join(","), "0")
        compare(host.results.currentIndex, 0)
        host.destroy()
    }

    Component {
        id: hostComponent

        Window {
            id: host

            width: 300
            height: 140
            visible: true
            property var rows: [
                { key: "alpha", label: "Alpha" },
                { key: "beta", label: "Beta" },
                { key: "gamma", label: "Gamma" }
            ]

            ListView {
                id: results
                anchors.fill: parent
                model: host.rows
                currentIndex: -1

                delegate: Rectangle {
                    required property var modelData
                    required property int index
                    width: results.width
                    height: 28
                    color: selection.selectedKeys.indexOf(modelData.key) !== -1
                           ? Theme.selection : "transparent"
                    Text {
                        anchors.fill: parent
                        text: String(parent.modelData.label)
                        color: Theme.text
                        verticalAlignment: Text.AlignVCenter
                    }
                }
            }

            ExtendedSelection {
                id: selection
                listView: results
                sourceModel: host.rows
                keyRole: "key"
            }

            property alias results: results
            property alias selection: selection
        }
    }

    Component {
        id: mutableModelHost

        Window {
            id: host

            width: 300
            height: 140
            visible: true

            ListModel {
                id: sourceRows
                ListElement { key: "alpha"; label: "Alpha" }
                ListElement { key: "beta"; label: "Beta" }
                ListElement { key: "gamma"; label: "Gamma" }
            }

            QtObject {
                id: results
                property var model: sourceRows
                property int currentIndex: -1
                property int count: sourceRows.count
                property int lastPositionedIndex: -1
                function positionViewAtIndex(index, mode) {
                    lastPositionedIndex = index
                }
            }

            ExtendedSelection {
                id: selection
                listView: results
                sourceModel: sourceRows
                keyRole: "key"
            }

            property alias rows: sourceRows
            property alias results: results
            property alias selection: selection
        }
    }
}
