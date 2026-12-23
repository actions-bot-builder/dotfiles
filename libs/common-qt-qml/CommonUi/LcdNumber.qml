import QtQuick
import CommonUi

// Pure Quick seven-segment readout for the QLCDNumber gallery contract.
// `segmentStyle` accepts flat, filled, or outline; flat is the gallery style.
Item {
    id: control

    property var value: 0
    property int numDigits: 5
    property string displayMode: "dec" // dec | hex | oct | bin
    property int decimals: 2
    property bool smallDecimalPoint: false
    property string segmentStyle: "flat" // flat | filled | outline
    property color segmentColor: Tokens.lcdForeground
    property color offSegmentColor: Tokens.lcdBackground
    property color backgroundColor: Tokens.lcdBackground
    property int digitSpacing: Tokens.lcdDigitGap
    property real segmentThickness: Tokens.lcdSegmentThickness

    readonly property string valueText: formatValue(value)
    readonly property var digitCells: parseCells(valueText)
    readonly property var displayCells: clippedCells(digitCells)
    readonly property string displayText: cellsToText(displayCells)
    readonly property bool hasOverflow: digitCells.length > numDigits

    signal overflow()

    implicitWidth: Math.max(Tokens.lcdMinWidth,
                            numDigits * Tokens.lcdDigitWidth
                            + Math.max(0, numDigits - 1) * digitSpacing
                            + 2 * Tokens.lcdPaddingInline)
    implicitHeight: Tokens.lcdHeight

    function formatValue(source) {
        if (typeof source !== "number")
            return String(source === null || source === undefined ? "" : source)
        if (!isFinite(source))
            return "?"

        const integer = Math.trunc(source)
        if (displayMode === "hex")
            return integer.toString(16).toUpperCase()
        if (displayMode === "oct")
            return integer.toString(8)
        if (displayMode === "bin")
            return integer.toString(2)
        if (Math.floor(source) === source)
            return String(integer)

        const places = Math.max(0, Math.min(10, decimals))
        return source.toFixed(places).replace(/(\.\d*?)0+$/, "$1").replace(/\.$/, "")
    }

    function parseCells(source) {
        const result = []
        const value = String(source)
        for (let i = 0; i < value.length; ++i) {
            const character = value.charAt(i)
            if (character === ".") {
                if (smallDecimalPoint && result.length > 0)
                    result[result.length - 1].decimal = true
                else
                    result.push({ glyph: ".", decimal: false })
                continue
            }
            result.push({ glyph: character.toUpperCase(), decimal: false })
        }
        return result
    }

    function clippedCells(cells) {
        const available = Math.max(1, Math.floor(numDigits))
        if (cells.length <= available)
            return cells
        return cells.slice(cells.length - available)
    }

    function cellsToText(cells) {
        let result = ""
        for (let i = 0; i < cells.length; ++i)
            result += cells[i].glyph + (cells[i].decimal ? "." : "")
        return result
    }

    function display(nextValue) {
        value = nextValue
    }

    function checkOverflow() {
        if (parseCells(formatValue(value)).length > Math.max(1, numDigits))
            overflow()
    }

    function clear() {
        value = ""
    }

    function segmentSet(glyph) {
        const patterns = {
            "0": "abcdef", "1": "bc", "2": "abged", "3": "abgcd",
            "4": "fgbc", "5": "afgcd", "6": "afgecd", "7": "abc",
            "8": "abcdefg", "9": "abfgcd",
            "A": "abcefg", "B": "fgcde", "C": "afed", "D": "bgcde",
            "E": "afged", "F": "afge", "H": "fge bc", "I": "bc",
            "J": "bcde", "L": "fed", "N": "ceg", "O": "abc def",
            "P": "abefg", "R": "eg", "S": "afgcd", "T": "fedg",
            "U": "bcdef", "Y": "bcfgd", "-": "g", "_": "d",
            "?": "abg e", " ": ""
        }
        return (patterns[glyph] || "").replace(/\s/g, "")
    }

    onValueChanged: {
        displayCanvas.requestPaint()
        checkOverflow()
    }
    onNumDigitsChanged: {
        if (numDigits < 1)
            numDigits = 1
        displayCanvas.requestPaint()
        checkOverflow()
    }
    onDisplayModeChanged: displayCanvas.requestPaint()
    onDecimalsChanged: displayCanvas.requestPaint()
    onSmallDecimalPointChanged: displayCanvas.requestPaint()
    onDisplayCellsChanged: displayCanvas.requestPaint()
    onSegmentStyleChanged: displayCanvas.requestPaint()
    onSegmentColorChanged: displayCanvas.requestPaint()
    onOffSegmentColorChanged: displayCanvas.requestPaint()
    onSegmentThicknessChanged: displayCanvas.requestPaint()

    Rectangle {
        anchors.fill: parent
        color: control.backgroundColor
    }

    Canvas {
        id: displayCanvas
        objectName: "lcdSegments"
        anchors.fill: parent
        antialiasing: true

        onPaint: {
            const context = getContext("2d")
            context.reset()
            const cells = control.displayCells
            const count = cells.length
            if (count === 0 || width <= 0 || height <= 0)
                return

            if (control.segmentStyle === "flat") {
                const capacity = Math.max(1, Math.floor(control.numDigits))
                const digitSpace = control.smallDecimalPoint ? 2 : 1
                const horizontalLength = Math.floor(width * 5
                        / (capacity * (5 + digitSpace) + digitSpace))
                const verticalLength = Math.floor(height * 5 / 12)
                const segmentLength = Math.max(1, Math.min(horizontalLength, verticalLength))
                const segmentWidth = Math.max(1, Math.floor(segmentLength / 5))
                const xAdvance = Math.floor(segmentLength * (5 + digitSpace) / 5)
                const xOffset = Math.floor((width - capacity * xAdvance
                                            + segmentLength / 5) / 2)
                const yOffset = Math.floor((height - segmentLength * 2) / 2)

                function fillPolygon(points) {
                    context.beginPath()
                    context.moveTo(points[0][0], points[0][1])
                    for (let point = 1; point < points.length; ++point)
                        context.lineTo(points[point][0], points[point][1])
                    context.closePath()
                    context.fillStyle = control.segmentColor
                    context.fill()
                }

                for (let index = 0; index < count; ++index) {
                    const cell = cells[index]
                    const x = xOffset + (capacity - count + index) * xAdvance
                    const y = yOffset
                    if (cell.glyph === ".") {
                        const dotX = control.smallDecimalPoint
                                ? x + segmentLength + Math.floor(segmentWidth / 2)
                                : x + Math.floor(segmentLength / 2)
                        const dotY = y + segmentLength * 2 - 1
                        context.beginPath()
                        context.rect(dotX, dotY, segmentWidth, segmentWidth)
                        context.fillStyle = control.segmentColor
                        context.fill()
                        continue
                    }

                    const length = segmentLength
                    const widthPx = segmentWidth
                    const topLeft = x
                    const top = y
                    const bottom = y + length * 2
                    const middle = y + length
                    const right = x + length - 1
                    const segmentShapes = {
                        a: [[topLeft, top], [x + length - 1, top],
                            [x + length - widthPx - 1, top + widthPx],
                            [x + widthPx, top + widthPx]],
                        f: [[topLeft, top + 1], [x + widthPx, top + 1 + widthPx],
                            [x + widthPx, top + 1 + length - Math.floor(widthPx / 2) - 2],
                            [topLeft, top + 1 + length - 2]],
                        b: [[right, top + 1], [right, top + 1 + length - 2],
                            [right - widthPx, top + 1 + length - Math.floor(widthPx / 2) - 2],
                            [right - widthPx, top + 1 + widthPx]],
                        g: [[topLeft, middle], [x + widthPx, middle - Math.floor(widthPx / 2)],
                            [x + length - widthPx - 1, middle - Math.floor(widthPx / 2)],
                            [right, middle], [x + length - widthPx - 1,
                            middle + Math.floor(widthPx / 2)],
                            [x + widthPx, middle + Math.floor(widthPx / 2)]],
                        e: [[topLeft, middle + 1],
                            [x + widthPx, middle + 1 + Math.floor(widthPx / 2)],
                            [x + widthPx, middle + 1 + length - widthPx - 2],
                            [topLeft, middle + 1 + length - 2]],
                        c: [[right, middle + 1], [right, middle + 1 + length - 2],
                            [right - widthPx, middle + 1 + length - widthPx - 2],
                            [right - widthPx, middle + 1 + Math.floor(widthPx / 2)]],
                        d: [[topLeft, bottom], [x + widthPx, bottom - widthPx],
                            [x + length - widthPx - 1, bottom - widthPx], [right, bottom]]
                    }
                    const active = control.segmentSet(cell.glyph)
                    for (const shapeName in segmentShapes) {
                        if (active.indexOf(shapeName) >= 0)
                            fillPolygon(segmentShapes[shapeName])
                    }
                    if (cell.decimal) {
                        context.beginPath()
                        context.rect(x + length + Math.floor(widthPx / 2), bottom - 1,
                                     widthPx, widthPx)
                        context.fillStyle = control.segmentColor
                        context.fill()
                    }
                }
                return
            }

            const capacity = Math.max(1, Math.floor(control.numDigits))
            const gap = Math.min(control.digitSpacing, width / Math.max(1, capacity * 2))
            const cellWidth = (width - gap * (capacity - 1)) / capacity
            const top = 0.5
            const bottom = height - 0.5
            const left = 0.5
            const right = cellWidth - 0.5
            const middle = height * 0.50
            const thickness = Math.min(control.segmentThickness, cellWidth * 0.25, height * 0.20)
            const bevel = thickness * 0.48

            function polygon(points, color, outline) {
                context.beginPath()
                context.moveTo(points[0][0], points[0][1])
                for (let point = 1; point < points.length; ++point)
                    context.lineTo(points[point][0], points[point][1])
                context.closePath()
                if (outline) {
                    context.strokeStyle = color
                    context.lineWidth = Math.max(1, thickness * 0.22)
                    context.stroke()
                } else {
                    context.fillStyle = color
                    context.fill()
                }
            }

            for (let index = 0; index < count; ++index) {
                const cell = cells[index]
                const x = (capacity - count + index) * (cellWidth + gap)
                const x0 = x + left
                const x1 = x + right
                const xm = (x0 + x1) / 2
                const y0 = top
                const ym = middle
                const y1 = bottom
                const t = thickness
                const b = bevel
                const shapes = {
                    a: [[x0 + b, y0], [x1 - b, y0], [x1, y0 + t / 2], [x1 - b, y0 + t], [x0 + b, y0 + t], [x0, y0 + t / 2]],
                    g: [[x0 + b, ym - t / 2], [x1 - b, ym - t / 2], [x1, ym], [x1 - b, ym + t / 2], [x0 + b, ym + t / 2], [x0, ym]],
                    d: [[x0 + b, y1 - t], [x1 - b, y1 - t], [x1, y1 - t / 2], [x1 - b, y1], [x0 + b, y1], [x0, y1 - t / 2]],
                    f: [[x0, y0 + b], [x0 + t / 2, y0], [x0 + t, y0 + b], [x0 + t, ym - b], [x0 + t / 2, ym], [x0, ym - b]],
                    b: [[x1 - t, y0 + b], [x1 - t / 2, y0], [x1, y0 + b], [x1, ym - b], [x1 - t / 2, ym], [x1 - t, ym - b]],
                    e: [[x0, ym + b], [x0 + t / 2, ym], [x0 + t, ym + b], [x0 + t, y1 - b], [x0 + t / 2, y1], [x0, y1 - b]],
                    c: [[x1 - t, ym + b], [x1 - t / 2, ym], [x1, ym + b], [x1, y1 - b], [x1 - t / 2, y1], [x1 - t, y1 - b]]
                }
                const active = control.segmentSet(cell.glyph)
                for (let shapeName in shapes) {
                    const lit = active.indexOf(shapeName) >= 0
                    const segmentColor = lit ? control.segmentColor : control.offSegmentColor
                    polygon(shapes[shapeName], segmentColor,
                            control.segmentStyle === "outline")
                }

                if (cell.decimal) {
                    context.beginPath()
                    context.arc(x1 + thickness * 0.35, y1 - thickness * 0.25,
                                thickness * 0.28, 0, Math.PI * 2)
                    context.fillStyle = control.segmentColor
                    context.fill()
                }
            }
        }
    }
}
