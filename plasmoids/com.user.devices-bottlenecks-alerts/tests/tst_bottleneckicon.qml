import QtQuick
import QtTest

TestCase {
    id: testCase
    name: "BottleneckIcon"
    when: windowShown

    Component {
        id: imageComponent
        Image {
            width: 32
            height: 32
            sourceSize.width: 64
            sourceSize.height: 64
        }
    }

    function test_iconAssetLoads() {
        const icon = createTemporaryObject(imageComponent, testCase, {
            source: Qt.resolvedUrl("../contents/images/bottleneck.svg")
        })
        verify(icon)
        tryCompare(icon, "status", Image.Ready, 3000)
    }

}
