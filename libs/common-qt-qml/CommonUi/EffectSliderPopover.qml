pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import CommonUi

// Compact live effect control matching the native 180 x 48 slider popover.
PopoverCard {
    id: control

    property int minimum: 0
    property int maximum: 100
    property bool signedValue: false
    property int value: minimum

    // QML property's `valueChanged` notification has no argument. Expose a
    // matching value-carrying signal for callers that mirror the native
    // EffectSliderPopover::valueChanged(int) contract.
    signal valueEdited(int newValue)

    readonly property alias slider: effectSlider
    readonly property alias valueLabel: percentageLabel

    width: 180
    height: 48
    implicitWidth: 180
    implicitHeight: 48

    function setValue(nextValue) {
        value = Math.max(Math.min(minimum, maximum),
                         Math.min(Math.max(minimum, maximum), Math.round(nextValue)))
    }

    function percentageText(number) {
        const integerValue = Math.round(number)
        return (signedValue && integerValue > 0 ? "+" : "") + integerValue + "%"
    }

    onValueChanged: {
        const boundedValue = Math.max(Math.min(minimum, maximum),
                                      Math.min(Math.max(minimum, maximum), value))
        if (boundedValue !== value) {
            value = boundedValue
            return
        }
        percentageLabel.text = percentageText(value)
        valueEdited(value)
    }

    RowLayout {
        x: 10
        y: 8
        width: 160
        height: 32
        spacing: 8

        Slider {
            id: effectSlider
            objectName: "effectSlider"
            Layout.fillWidth: true
            Layout.fillHeight: true
            from: Math.min(control.minimum, control.maximum)
            to: Math.max(control.minimum, control.maximum)
            stepSize: 1
            snapMode: Slider.SnapAlways
            value: control.value
            Accessible.name: qsTr("Effect value")

            onMoved: control.value = Math.round(value)
        }

        Text {
            renderType: Text.NativeRendering
            id: percentageLabel
            objectName: "effectPercentageLabel"
            Layout.preferredWidth: 40
            Layout.fillHeight: true
            verticalAlignment: Text.AlignVCenter
            horizontalAlignment: Text.AlignRight
            text: control.percentageText(control.value)
            color: Theme.text
            font.family: Theme.monoFontFamily
            font.pixelSize: Theme.xsFontSize
        }
    }
}
