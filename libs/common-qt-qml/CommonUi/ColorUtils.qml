pragma Singleton

import QtQuick

QtObject {
    id: root

    function colorFromDigits(digits) {
        let hex = digits
        if (hex.length === 3 || hex.length === 4) {
            let expanded = ""
            for (let index = 0; index < hex.length; ++index)
                expanded += hex.charAt(index) + hex.charAt(index)
            hex = expanded
        }
        if (hex.length !== 6 && hex.length !== 8)
            return null
        if (!/^[0-9a-fA-F]+$/.test(hex))
            return null

        const red = parseInt(hex.slice(0, 2), 16)
        const green = parseInt(hex.slice(2, 4), 16)
        const blue = parseInt(hex.slice(4, 6), 16)
        const alpha = hex.length === 8 ? parseInt(hex.slice(6, 8), 16) : 255
        return Qt.rgba(red / 255, green / 255, blue / 255, alpha / 255)
    }

    function parseHexColor(text) {
        const trimmed = String(text === undefined || text === null ? "" : text).trim()
        if (trimmed.length === 0 || trimmed.length > 60)
            return null

        let match = /^#([0-9a-fA-F]{3,4}|[0-9a-fA-F]{6}|[0-9a-fA-F]{8})$/.exec(trimmed)
        if (match !== null)
            return colorFromDigits(match[1])

        match = /^0x([0-9a-fA-F]{6}|[0-9a-fA-F]{8})$/i.exec(trimmed)
        if (match !== null)
            return colorFromDigits(match[1])

        if (trimmed.indexOf("\n") === -1) {
            match = /#([0-9a-fA-F]{8}|[0-9a-fA-F]{6}|[0-9a-fA-F]{3,4})\b/.exec(trimmed)
            if (match !== null)
                return colorFromDigits(match[1])
        }
        return null
    }

    function channelByte(channel) {
        return Math.max(0, Math.min(255, Math.round(Number(channel) * 255)))
    }

    function hexByte(value) {
        return Math.max(0, Math.min(255, Math.round(value))).toString(16).padStart(2, "0").toUpperCase()
    }

    function toHexString(color) {
        if (color === null || color === undefined)
            return ""
        const red = channelByte(color.r)
        const green = channelByte(color.g)
        const blue = channelByte(color.b)
        const alpha = channelByte(color.a)
        const rgb = "#" + hexByte(red) + hexByte(green) + hexByte(blue)
        return alpha === 255 ? rgb : rgb + hexByte(alpha)
    }

    function accessibleTextColor(background) {
        if (background === null || background === undefined)
            return Qt.rgba(1, 1, 1, 1)

        return relativeLuminance(background) > 0.179
                ? Qt.rgba(0, 0, 0, 1) : Qt.rgba(1, 1, 1, 1)
    }

    // The QML side of CommonUi::contrastTextColor(): pick the ink with the
    // higher WCAG contrast ratio against `background`.
    function linearChannel(channel) {
        return channel <= 0.03928 ? channel / 12.92 : Math.pow((channel + 0.055) / 1.055, 2.4)
    }

    function relativeLuminance(color) {
        return 0.2126 * linearChannel(color.r) + 0.7152 * linearChannel(color.g)
                + 0.0722 * linearChannel(color.b)
    }

    function contrastRatio(a, b) {
        const high = Math.max(a, b)
        const low = Math.min(a, b)
        return (high + 0.05) / (low + 0.05)
    }

    function contrastTextColor(background, primary, onAccent) {
        if (background === null || background === undefined)
            return primary
        const backgroundLuminance = relativeLuminance(background)
        const primaryRatio = contrastRatio(backgroundLuminance, relativeLuminance(primary))
        const onAccentRatio = contrastRatio(backgroundLuminance, relativeLuminance(onAccent))
        return onAccentRatio >= primaryRatio ? onAccent : primary
    }

    function lighten(color, amount) {
        return adjust(color, amount, true)
    }

    function darken(color, amount) {
        return adjust(color, amount, false)
    }

    function adjust(color, amount, towardWhite) {
        const clamped = Math.max(0, Math.min(1, Number(amount)))
        const mix = channel => {
            const value = channelByte(channel)
            return towardWhite
                    ? Math.min(255, Math.floor(value + (255 - value) * clamped))
                    : Math.max(0, Math.floor(value * (1 - clamped)))
        }
        return Qt.rgba(mix(color.r) / 255, mix(color.g) / 255, mix(color.b) / 255,
                       Number(color.a))
    }

    function createColorSquare(parent, color, size, radius) {
        if (!parent || color === null || color === undefined)
            return null
        const squareSize = size === undefined ? 22 : Math.floor(Number(size))
        if (!Number.isFinite(squareSize) || squareSize <= 0)
            return null
        return root.colorSquareComponent.createObject(parent, {
            width: squareSize,
            height: squareSize,
            colorValue: color,
            swatchRadius: radius === undefined ? 4 : Number(radius)
        })
    }

    property Component colorSquareComponent: Component {
        Item {
            id: square
            property color colorValue: "transparent"
            property real swatchRadius: 4

            Canvas {
                id: checkerboard
                anchors.fill: parent
                visible: square.colorValue.a < 1
                onPaint: {
                    const context = getContext("2d")
                    context.clearRect(0, 0, width, height)
                    const cellSize = 4
                    for (let x = 0; x < width; x += cellSize) {
                        for (let y = 0; y < height; y += cellSize) {
                            const alternate = (Math.floor(x / cellSize) + Math.floor(y / cellSize)) % 2 === 0
                            context.fillStyle = alternate ? "#323232" : "#5a5a5a"
                            context.fillRect(x, y, cellSize, cellSize)
                        }
                    }
                }
                onVisibleChanged: requestPaint()
                Component.onCompleted: requestPaint()
            }

            Rectangle {
                anchors.fill: parent
                anchors.margins: 1
                radius: square.swatchRadius
                color: square.colorValue
                antialiasing: true
                border.width: 1.2
                border.color: {
                    const red = Math.round(square.colorValue.r * 255)
                    const green = Math.round(square.colorValue.g * 255)
                    const blue = Math.round(square.colorValue.b * 255)
                    const lightness = Math.floor((Math.max(red, green, blue)
                                                 + Math.min(red, green, blue)) / 2)
                    return lightness < 45 ? Qt.rgba(90 / 255, 115 / 255, 130 / 255, 1)
                                          : Qt.rgba(30 / 255, 45 / 255, 55 / 255, 1)
                }
            }
        }
    }
}
