import QtQuick
import QtTest
import "../contents/ui/BottleneckUtils.js" as BottleneckUtils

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

    function test_deviceIconTypeClassifiesModels() {
        compare(BottleneckUtils.deviceIconType("Arctis Nova Pro"), "headset")
        compare(BottleneckUtils.deviceIconType("WH-1000XM5"), "headset")
        compare(BottleneckUtils.deviceIconType("Logitech G502"), "mouse")
        compare(BottleneckUtils.deviceIconType("MX Master"), "mouse")
        compare(BottleneckUtils.deviceIconType("Generic battery"), "battery")
        compare(BottleneckUtils.deviceIconType(""), "battery")
        compare(BottleneckUtils.deviceIconType(null), "battery")
    }

    function test_deviceIconSourceEmbedsSvgAndFill() {
        const source = BottleneckUtils.deviceIconSource("mouse", "#123456")
        verify(source.indexOf("data:image/svg+xml;utf8,") === 0)
        const svg = decodeURIComponent(source.slice("data:image/svg+xml;utf8,".length))
        verify(svg.indexOf("viewBox=\"0 0 24 24\"") !== -1)
        verify(svg.indexOf("fill=\"#123456\"") !== -1)
        verify(svg.indexOf("M13 1.07V9h7") !== -1)
        verify(BottleneckUtils.deviceIconSource("battery", "#123456")
                   .indexOf(encodeURIComponent("M7 2h10v2")) !== -1)
    }

}
