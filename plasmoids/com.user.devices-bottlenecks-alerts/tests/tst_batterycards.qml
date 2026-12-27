import QtQuick
import QtQuick.Window
import QtTest
import CommonUi 1.0 as UI
import "../contents/ui" as Bottleneck

TestCase {
    id: testCase
    name: "BatteryCards"
    when: windowShown

    Window {
        id: hostWindow
        width: 360
        height: 240
        visible: true
    }

    Component {
        id: cardComponent
        Bottleneck.BatteryCard {
            width: 300
            battery: ({
                model: "Mouse",
                type: "mouse",
                percentage: 55,
                is_low: false
            })
        }
    }

    function test_iconUsesNarrowSlotAndMeterIsThin() {
        const card = createTemporaryObject(cardComponent, hostWindow.contentItem)
        verify(card)

        const model = findChild(card, "batteryModel")
        const icon = findChild(card, "batteryIcon")
        const meter = findChild(card, "batteryMeter")
        verify(model && icon && meter)
        compare(model.text, "Mouse")

        tryCompare(icon, "status", Image.Ready)
        tryCompare(icon, "height", UI.Theme.space32)
        compare(icon.width, UI.Theme.space24)
        compare(icon.paintedWidth, UI.Theme.space24)
        compare(icon.paintedHeight, UI.Theme.space24)

        compare(meter.barHeight, UI.Theme.space4)
        compare(meter.implicitHeight, UI.Theme.space4)
        const track = findChild(meter, "meterBarTrack")
        verify(track)
        compare(track.height, UI.Theme.space4)
    }

    function test_lowBatteryOnlyColorsMeterAndIcon() {
        const card = createTemporaryObject(cardComponent, hostWindow.contentItem, {
            battery: ({ model: "Mouse", type: "mouse", percentage: 10, is_low: true })
        })
        verify(card)
        compare(card.barFill.toString(), UI.Theme.danger.toString())
        compare(card.color.toString(), UI.Theme.surface.toString())
        compare(card.border.color.toString(), UI.Theme.border.toString())
        const model = findChild(card, "batteryModel")
        const icon = findChild(card, "batteryIcon")
        verify(model && icon)
        compare(model.color.toString(), UI.Theme.text.toString())
        const source = decodeURIComponent(String(icon.source).replace(/^data:image\/svg\+xml;utf8,/, ""))
        verify(source.indexOf('fill="' + UI.Theme.danger.toString() + '"') !== -1)
    }
}
