pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Window
import QtTest
import CommonUi

TestCase {
    id: testCase
    name: "CommonUiSelectionKeeper"

    function createHost() {
        const host = hostComponent.createObject(testCase)
        verify(host !== null, "selection keeper fixture did not instantiate")
        tryVerify(() => host.active)
        return host
    }

    function test_rebuildRestoresStableKeyAfterRowsMove() {
        const host = createHost()
        host.results.currentIndex = 1
        verify(host.keeper.captureCurrent())
        compare(host.keeper.key, "beta")

        host.keeper.beginRebuild()
        host.results.model = [
            { key: "beta", label: "Beta" },
            { key: "alpha", label: "Alpha" }
        ]
        host.results.currentIndex = -1

        verify(host.keeper.endRebuild())
        compare(host.results.currentIndex, 0)
        compare(host.keeper.key, "beta")
        host.destroy()
    }

    function test_missingKeyDoesNotMoveCurrentSelection() {
        const host = createHost()
        host.results.currentIndex = 1
        host.keeper.setKey("missing")

        verify(!host.keeper.restore())
        compare(host.results.currentIndex, 1)
        host.destroy()
    }

    Component {
        id: hostComponent

        Window {
            id: host

            width: 280
            height: 120
            visible: true

            ListView {
                id: results

                anchors.fill: parent
                model: [
                    { key: "alpha", label: "Alpha" },
                    { key: "beta", label: "Beta" },
                    { key: "gamma", label: "Gamma" }
                ]
                currentIndex: -1
                onCurrentIndexChanged: keeper.captureCurrent()

                delegate: Text {
                    required property var modelData
                    required property int index
                    width: host.width
                    height: 28
                    text: String(modelData.label)
                }
            }

            SelectionKeeper {
                id: keeper

                listView: results
                keyRole: "key"
            }

            property alias results: results
            property alias keeper: keeper
        }
    }
}
