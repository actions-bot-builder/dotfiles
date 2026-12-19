pragma Singleton

import QtQuick
import "Services.js" as Services

// Color math is shared with the Qt Widgets API. Only the small QML swatch
// component stays here because it belongs to Qt Quick's scene graph.
QtObject {
    id: root

    function parseHexColor(text) {
        const color = Services.utilities().parseHexColor(text)
        return color === undefined ? null : color
    }
    function toHexString(color) { return Services.utilities().toHexString(color) }
    function accessibleTextColor(background) {
        return Services.utilities().accessibleTextColor(background)
    }
    function contrastTextColor(background, primary, onAccent) {
        return Services.utilities().contrastTextColor(background, primary, onAccent)
    }
    function lighten(color, amount) { return Services.utilities().lighten(color, amount) }
    function darken(color, amount) { return Services.utilities().darken(color, amount) }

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
                anchors.fill: parent
                visible: square.colorValue.a < 1
                onPaint: {
                    const context = getContext("2d")
                    context.clearRect(0, 0, width, height)
                    const cellSize = 4
                    for (let x = 0; x < width; x += cellSize) {
                        for (let y = 0; y < height; y += cellSize) {
                            const alternate = (Math.floor(x / cellSize)
                                               + Math.floor(y / cellSize)) % 2 === 0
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
                border.color: Math.floor((Math.max(square.colorValue.r,
                                                  square.colorValue.g,
                                                  square.colorValue.b)
                                        + Math.min(square.colorValue.r,
                                                   square.colorValue.g,
                                                   square.colorValue.b)) * 127.5) < 45
                             ? "#5a7382" : "#1e2d37"
            }
        }
    }
}
