pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls as QQC
import Watchers.Native 1.0 as NativeBridge

QQC.Popup {
    id: control

    property color initialColor: Theme.accent
    property color selectedColor: initialColor
    property bool alphaEnabled: true
    property int maximumRecentColors: 16
    /// Injectable in tests; the default service shares history with the C++ picker.
    property var historyStore: NativeBridge.NativeColorHistory
    property var recentColors: []
    property string persistenceError: ""

    readonly property var presetColors: [Theme.accent, Theme.success, Theme.warning,
        Theme.danger, Theme.orange, Theme.teal, Theme.violet, Theme.rose,
        Theme.info, Theme.text, Theme.muted, Theme.surface]
    readonly property bool validHex: /^#?(?:[0-9a-fA-F]{3,4}|[0-9a-fA-F]{6}|[0-9a-fA-F]{8})$/.test(hexField.text.trim())

    property real hue: 0.58
    property real saturation: 0.55
    property real hsvValue: 0.92
    property real alpha: 1.0
    property bool loadedRecentColors: false

    signal colorAccepted(color selectedColor)
    signal colorCanceled()
    signal persistenceFailed(string error)

    width: 300
    padding: Theme.space12
    modal: true
    focus: true
    closePolicy: QQC.Popup.CloseOnEscape | QQC.Popup.CloseOnPressOutside

    function clamp(value) {
        return Math.max(0, Math.min(1, value))
    }

    function setColor(colorValue) {
        selectedColor = alphaEnabled ? colorValue : Qt.rgba(colorValue.r, colorValue.g, colorValue.b, 1)
        const colorHue = selectedColor.hsvHue
        hue = colorHue < 0 ? hue : clamp(colorHue)
        saturation = clamp(selectedColor.hsvSaturation)
        hsvValue = clamp(selectedColor.hsvValue)
        alpha = clamp(selectedColor.a)
        hexField.text = colorToHex(selectedColor)
        syncNumericFields()
    }

    function updateFromHsv() {
        selectedColor = Qt.hsva(clamp(hue), clamp(saturation), clamp(hsvValue),
                                 alphaEnabled ? clamp(alpha) : 1.0)
        hexField.text = colorToHex(selectedColor)
        syncNumericFields()
    }

    function channelByte(channel) {
        return Math.max(0, Math.min(255, Math.round(Number(channel) * 255)))
    }

    function syncNumericFields() {
        redField.value = channelByte(selectedColor.r)
        greenField.value = channelByte(selectedColor.g)
        blueField.value = channelByte(selectedColor.b)
        hueField.value = Math.round(clamp(hue) * 360) % 360
        saturationField.value = channelByte(saturation)
        valueField.value = channelByte(hsvValue)
        alphaField.value = channelByte(selectedColor.a)
    }

    function setRgbChannels(red, green, blue) {
        const opacity = alphaEnabled ? clamp(alpha) : 1
        setColor(Qt.rgba(clamp(Number(red) / 255), clamp(Number(green) / 255),
                         clamp(Number(blue) / 255), opacity))
    }

    function setHsvChannels(hueDegrees, saturationByte, valueByte) {
        hue = clamp(Number(hueDegrees) / 360)
        saturation = clamp(Number(saturationByte) / 255)
        hsvValue = clamp(Number(valueByte) / 255)
        updateFromHsv()
    }

    function setAlphaChannel(alphaByte) {
        alpha = alphaEnabled ? clamp(Number(alphaByte) / 255) : 1
        updateFromHsv()
    }

    function colorToHex(colorValue) {
        const channel = value => Math.max(0, Math.min(255, Math.round(value * 255)))
        const hex = value => channel(value).toString(16).padStart(2, "0").toUpperCase()
        const rgb = "#" + hex(colorValue.r) + hex(colorValue.g) + hex(colorValue.b)
        return colorValue.a < 1 ? rgb + hex(colorValue.a) : rgb
    }

    function parseHex(value) {
        let digits = String(value || "").trim()
        if (digits.startsWith("#"))
            digits = digits.slice(1)
        if (!/^(?:[0-9a-fA-F]{3,4}|[0-9a-fA-F]{6}|[0-9a-fA-F]{8})$/.test(digits))
            return null
        if (digits.length === 3 || digits.length === 4)
            digits = digits.split("").map(digit => digit + digit).join("")
        const hasAlpha = digits.length === 8
        const red = parseInt(digits.slice(0, 2), 16) / 255
        const green = parseInt(digits.slice(2, 4), 16) / 255
        const blue = parseInt(digits.slice(4, 6), 16) / 255
        const opacity = hasAlpha ? parseInt(digits.slice(6, 8), 16) / 255 : 1
        return Qt.rgba(red, green, blue, opacity)
    }

    function commitHex() {
        let parsed = parseHex(hexField.text)
        if (parsed === null)
            return false
        if (!alphaEnabled)
            parsed = Qt.rgba(parsed.r, parsed.g, parsed.b, 1)
        setColor(parsed)
        return true
    }

    function loadRecentColors() {
        if (loadedRecentColors)
            return
        loadedRecentColors = true
        try {
            const values = historyStore ? historyStore.customColors() : []
            recentColors = Array.from(values || []).map(value => String(value))
                    .slice(0, maximumRecentColors)
            persistenceError = ""
        } catch (error) {
            recentColors = []
            persistenceError = String(error)
            persistenceFailed(persistenceError)
        }
    }

    function persistRecentColor(colorValue) {
        let saved = false
        let errorMessage = ""
        try {
            saved = !!historyStore && historyStore.rememberCustomColor(colorValue)
        } catch (error) {
            errorMessage = String(error)
        }
        persistenceError = saved ? "" : errorMessage || qsTr("Could not save recent colors")
        if (!saved) {
            persistenceFailed(persistenceError)
        }
        return saved
    }

    function rememberColor(colorValue) {
        const value = colorToHex(colorValue)
        const saved = persistRecentColor(colorValue)
        if (saved) {
            recentColors = Array.from(historyStore.customColors())
                    .map(item => String(item)).slice(0, maximumRecentColors)
            return true
        }
        const next = recentColors.filter(item => String(item).toLowerCase() !== value.toLowerCase())
        next.unshift(value)
        recentColors = next.slice(0, maximumRecentColors)
        return false
    }

    function acceptColor() {
        if (!validHex)
            return
        if (!commitHex())
            return
        rememberColor(selectedColor)
        colorAccepted(selectedColor)
        close()
    }

    function cancelColor() {
        setColor(initialColor)
        colorCanceled()
        close()
    }

    onOpened: {
        loadRecentColors()
        // QColorDialog starts with the requested RGB value but deliberately
        // clears its alpha, even when the alpha control is enabled.
        setColor(Qt.rgba(initialColor.r, initialColor.g, initialColor.b, 1))
    }
    Component.onCompleted: setColor(initialColor)
    onHistoryStoreChanged: {
        loadedRecentColors = false
        recentColors = []
        if (opened)
            loadRecentColors()
    }

    background: Rectangle {
        radius: Theme.cardRadius
        color: Theme.surface
        border.width: 1
        border.color: Theme.border
    }

    contentItem: Column {
        width: control.width - 2 * control.padding
        spacing: Theme.space8

        Label {
            width: parent.width
            text: qsTr("Choose color")
            textStyle: "section"
        }

        Item {
            id: svPicker

            width: parent.width
            height: 136
            clip: true
            Accessible.name: qsTr("Color saturation and brightness")

            Rectangle {
                anchors.fill: parent
                color: Qt.hsva(control.hue, 1, 1, 1)
            }

            Rectangle {
                anchors.fill: parent
                gradient: Gradient {
                    orientation: Gradient.Horizontal
                    GradientStop { position: 0.0; color: "white" }
                    GradientStop { position: 1.0; color: "transparent" }
                }
            }

            Rectangle {
                anchors.fill: parent
                gradient: Gradient {
                    GradientStop { position: 0.0; color: "transparent" }
                    GradientStop { position: 1.0; color: "black" }
                }
            }

            Rectangle {
                x: Math.max(0, Math.min(width - this.width, control.saturation * svPicker.width - width / 2))
                y: Math.max(0, Math.min(height - this.height, (1 - control.hsvValue) * svPicker.height - height / 2))
                width: 14
                height: 14
                radius: 7
                color: "transparent"
                border.width: 2
                border.color: "white"
                Rectangle {
                    anchors.centerIn: parent
                    width: 4
                    height: 4
                    radius: 2
                    color: "black"
                }
            }

            MouseArea {
                anchors.fill: parent
                acceptedButtons: Qt.LeftButton
                cursorShape: Qt.PointingHandCursor
                onPressed: (mouse) => updateColor(mouse)
                onPositionChanged: (mouse) => {
                    if (pressed)
                        updateColor(mouse)
                }

                function updateColor(mouse) {
                    control.saturation = control.clamp(mouse.x / width)
                    control.hsvValue = 1 - control.clamp(mouse.y / height)
                    control.updateFromHsv()
                }
            }
        }

        Row {
            width: parent.width
            spacing: Theme.space8

            Label {
                width: 44
                height: parent.height
                text: qsTr("Hue")
                textStyle: "muted"
                verticalAlignment: Text.AlignVCenter
            }

            Item {
                id: huePicker

                width: parent.width - 44 - parent.spacing
                height: 20
                anchors.verticalCenter: parent.verticalCenter

                Rectangle {
                    anchors.fill: parent
                    radius: height / 2
                    gradient: Gradient {
                        orientation: Gradient.Horizontal
                        GradientStop { position: 0.0; color: "red" }
                        GradientStop { position: 0.17; color: "yellow" }
                        GradientStop { position: 0.33; color: "lime" }
                        GradientStop { position: 0.50; color: "cyan" }
                        GradientStop { position: 0.67; color: "blue" }
                        GradientStop { position: 0.83; color: "magenta" }
                        GradientStop { position: 1.0; color: "red" }
                    }
                }

                Rectangle {
                    x: Math.max(0, Math.min(width - this.width, control.hue * huePicker.width - width / 2))
                    y: -2
                    width: 8
                    height: parent.height + 4
                    radius: 4
                    color: Theme.text
                    border.width: 1
                    border.color: Theme.window
                }

                MouseArea {
                    anchors.fill: parent
                    cursorShape: Qt.SizeHorCursor
                    onPressed: (mouse) => setHue(mouse)
                    onPositionChanged: (mouse) => {
                        if (pressed)
                            setHue(mouse)
                    }

                    function setHue(mouse) {
                        control.hue = control.clamp(mouse.x / width)
                        control.updateFromHsv()
                    }
                }
            }
        }

        Row {
            width: parent.width
            height: Tokens.geometryControlHeightPx
            spacing: Theme.space4

            Label {
                width: 32
                height: parent.height
                text: qsTr("RGB")
                textStyle: "muted"
                verticalAlignment: Text.AlignVCenter
            }

            Row {
                height: parent.height
                spacing: Theme.space2

                Label { width: 10; height: parent.height; text: qsTr("R"); textStyle: "muted"; verticalAlignment: Text.AlignVCenter }
                SpinBox {
                    id: redField
                    objectName: "colorRedInput"
                    width: 64
                    height: parent.height
                    from: 0
                    to: 255
                    Accessible.name: qsTr("Red, 0 to 255")
                    onValueModified: control.setRgbChannels(value, greenField.value, blueField.value)
                }
            }

            Row {
                height: parent.height
                spacing: Theme.space2

                Label { width: 10; height: parent.height; text: qsTr("G"); textStyle: "muted"; verticalAlignment: Text.AlignVCenter }
                SpinBox {
                    id: greenField
                    objectName: "colorGreenInput"
                    width: 64
                    height: parent.height
                    from: 0
                    to: 255
                    Accessible.name: qsTr("Green, 0 to 255")
                    onValueModified: control.setRgbChannels(redField.value, value, blueField.value)
                }
            }

            Row {
                height: parent.height
                spacing: Theme.space2

                Label { width: 10; height: parent.height; text: qsTr("B"); textStyle: "muted"; verticalAlignment: Text.AlignVCenter }
                SpinBox {
                    id: blueField
                    objectName: "colorBlueInput"
                    width: 64
                    height: parent.height
                    from: 0
                    to: 255
                    Accessible.name: qsTr("Blue, 0 to 255")
                    onValueModified: control.setRgbChannels(redField.value, greenField.value, value)
                }
            }
        }

        Row {
            width: parent.width
            height: Tokens.geometryControlHeightPx
            spacing: Theme.space4

            Label {
                width: 32
                height: parent.height
                text: qsTr("HSV")
                textStyle: "muted"
                verticalAlignment: Text.AlignVCenter
            }

            Row {
                height: parent.height
                spacing: Theme.space2

                Label { width: 10; height: parent.height; text: qsTr("H"); textStyle: "muted"; verticalAlignment: Text.AlignVCenter }
                SpinBox {
                    id: hueField
                    objectName: "colorHueInput"
                    width: 64
                    height: parent.height
                    from: 0
                    to: 359
                    Accessible.name: qsTr("Hue, 0 to 359 degrees")
                    onValueModified: control.setHsvChannels(value, saturationField.value, valueField.value)
                }
            }

            Row {
                height: parent.height
                spacing: Theme.space2

                Label { width: 10; height: parent.height; text: qsTr("S"); textStyle: "muted"; verticalAlignment: Text.AlignVCenter }
                SpinBox {
                    id: saturationField
                    objectName: "colorSaturationInput"
                    width: 64
                    height: parent.height
                    from: 0
                    to: 255
                    Accessible.name: qsTr("Saturation, 0 to 255")
                    onValueModified: control.setHsvChannels(hueField.value, value, valueField.value)
                }
            }

            Row {
                height: parent.height
                spacing: Theme.space2

                Label { width: 10; height: parent.height; text: qsTr("V"); textStyle: "muted"; verticalAlignment: Text.AlignVCenter }
                SpinBox {
                    id: valueField
                    objectName: "colorValueInput"
                    width: 64
                    height: parent.height
                    from: 0
                    to: 255
                    Accessible.name: qsTr("Value, 0 to 255")
                    onValueModified: control.setHsvChannels(hueField.value, saturationField.value, value)
                }
            }
        }

        Row {
            width: parent.width
            spacing: Theme.space8
            visible: control.alphaEnabled

            Label {
                width: 44
                height: parent.height
                text: qsTr("Alpha")
                textStyle: "muted"
                verticalAlignment: Text.AlignVCenter
            }

            Item {
                id: alphaPicker

                width: parent.width - 44 - 2 * parent.spacing - alphaField.width
                height: 20
                anchors.verticalCenter: parent.verticalCenter

                Rectangle {
                    anchors.fill: parent
                    radius: height / 2
                    color: Theme.elevated
                    border.width: 1
                    border.color: Theme.borderSubtle
                }

                Rectangle {
                    anchors.fill: parent
                    radius: height / 2
                    gradient: Gradient {
                        orientation: Gradient.Horizontal
                        GradientStop { position: 0.0; color: Qt.rgba(control.selectedColor.r, control.selectedColor.g, control.selectedColor.b, 0) }
                        GradientStop { position: 1.0; color: Qt.rgba(control.selectedColor.r, control.selectedColor.g, control.selectedColor.b, 1) }
                    }
                }

                Rectangle {
                    x: Math.max(0, Math.min(width - this.width, control.alpha * alphaPicker.width - width / 2))
                    y: -2
                    width: 8
                    height: parent.height + 4
                    radius: 4
                    color: Theme.text
                    border.width: 1
                    border.color: Theme.window
                }

                MouseArea {
                    anchors.fill: parent
                    cursorShape: Qt.SizeHorCursor
                    onPressed: (mouse) => setAlpha(mouse)
                    onPositionChanged: (mouse) => {
                        if (pressed)
                            setAlpha(mouse)
                    }

                    function setAlpha(mouse) {
                        control.alpha = control.clamp(mouse.x / width)
                        control.updateFromHsv()
                    }
                }
            }

            SpinBox {
                id: alphaField
                objectName: "colorAlphaInput"
                width: 64
                height: Tokens.geometryControlHeightPx
                from: 0
                to: 255
                Accessible.name: qsTr("Alpha, 0 to 255")
                onValueModified: control.setAlphaChannel(value)
            }
        }

        Row {
            width: parent.width
            height: Tokens.geometryControlHeightPx
            spacing: Theme.space8

            Rectangle {
                width: height
                height: parent.height
                radius: Theme.xsRadius
                color: control.selectedColor
                border.width: 1
                border.color: Theme.border
                Accessible.name: qsTr("Current color preview")
            }

            TextField {
                id: hexField

                width: parent.width - parent.height - parent.spacing - 64
                height: parent.height
                compact: true
                placeholderText: qsTr("#RRGGBB[AA]")
                font.family: Theme.monoFontFamily
                validation: control.validHex ? "none" : "error"
                Accessible.name: qsTr("Hex color value")
                onAccepted: control.commitHex()
                onEditingFinished: control.commitHex()
            }

            ColorSwatchButton {
                width: 56
                height: parent.height
                showValue: false
                colorValue: control.selectedColor
                enabled: false
                Accessible.name: qsTr("Selected color preview")
            }
        }

        Flow {
            width: parent.width
            spacing: Theme.space4

            Label {
                width: parent.width
                visible: true
                text: qsTr("Palette")
                textStyle: "muted"
            }

            Repeater {
                model: control.presetColors

                ColorSwatchButton {
                    required property var modelData

                    width: 22
                    height: 22
                    showValue: false
                    colorValue: modelData
                    Accessible.name: qsTr("Use palette color %1").arg(colorValue.toString())
                    onColorRequested: control.setColor(colorValue)
                }
            }
        }

        Flow {
            width: parent.width
            spacing: Theme.space4
            visible: control.recentColors.length > 0

            Label {
                width: parent.width
                text: qsTr("Recent")
                textStyle: "muted"
            }

            Repeater {
                model: control.recentColors

                ColorSwatchButton {
                    required property string modelData

                    width: 22
                    height: 22
                    showValue: false
                    colorValue: modelData
                    Accessible.name: qsTr("Use recent color %1").arg(modelData)
                    onColorRequested: {
                        const parsed = control.parseHex(modelData)
                        if (parsed !== null)
                            control.setColor(parsed)
                    }
                }
            }
        }

        Label {
            width: parent.width
            visible: control.persistenceError.length > 0
            text: control.persistenceError
            textStyle: "muted"
            color: Theme.dangerHover
        }

        Row {
            width: parent.width
            spacing: Theme.space6

            Item { width: Math.max(0, parent.width - cancelButton.width - acceptButton.width - parent.spacing); height: 1 }

            Button {
                id: cancelButton

                compact: true
                text: qsTr("Cancel")
                variant: "muted"
                onClicked: control.cancelColor()
            }

            Button {
                id: acceptButton

                compact: true
                text: qsTr("Choose")
                variant: "primary"
                enabled: control.validHex
                onClicked: control.acceptColor()
            }
        }
    }
}
