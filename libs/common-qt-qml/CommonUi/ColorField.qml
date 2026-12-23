import QtQuick

Item {
    id: control

    property alias value: field.text
    property alias text: field.text
    property alias textField: field
    property color fallbackColor: Theme.surface
    property bool alphaEnabled: true

    readonly property var parsedValue: picker.parseHex(field.text)
    readonly property bool validColor: field.text.trim().length > 0 && parsedValue !== null
    readonly property color colorValue: validColor ? parsedValue : fallbackColor

    signal colorSelected(color value)
    signal colorCleared()

    implicitWidth: 260
    implicitHeight: field.implicitHeight

    Row {
        anchors.fill: parent
        spacing: Tokens.space4

        TextField {
            id: field

            width: parent.width - swatch.width - parent.spacing
            height: parent.height
            clearButtonEnabled: true
            placeholderText: qsTr("#RRGGBB")
            font.family: Theme.monoFontFamily
            validation: field.text.trim().length === 0 ? "none"
                        : control.validColor ? "none" : "error"
            Accessible.name: qsTr("Hex color value")
            onCleared: control.colorCleared()
            onEditingFinished: {
                if (!control.validColor)
                    return
                const normalized = picker.colorToHex(control.parsedValue)
                field.text = normalized
                control.colorSelected(control.colorValue)
            }
        }

        ColorSwatchButton {
            id: swatch

            width: Tokens.geometryControlHeightPx + Tokens.space8
            height: parent.height
            showValue: false
            colorValue: control.colorValue
            Accessible.name: qsTr("Choose color")
            onColorRequested: picker.open()
        }
    }

    ColorPickerPopup {
        id: picker

        initialColor: control.colorValue
        alphaEnabled: control.alphaEnabled
        onColorAccepted: selectedColor => {
            field.text = colorToHex(selectedColor)
            control.colorSelected(selectedColor)
        }
    }
}
