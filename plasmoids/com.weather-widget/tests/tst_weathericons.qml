// Plasma exposes context properties at runtime; qmllint lints the file standalone.
// qmllint disable unqualified
import QtQuick
import QtTest

import "../contents/code/icons.js" as IconTools

TestCase {
    id: testCase
    name: "WeatherIconsLayout"
    when: windowShown

    width: 320
    height: 160

    FontLoader {
        id: weatherFont
        source: Qt.resolvedUrl("../contents/fonts/weathericons-regular-webfont-2.0.11.ttf")
    }

    FontMetrics {
        id: metrics12
        font.family: weatherFont.name
        font.pixelSize: 12
    }

    FontMetrics {
        id: metrics14
        font.family: weatherFont.name
        font.pixelSize: 14
    }

    Canvas {
        id: curveCanvas
        width: 240
        height: 120

        Path {
            id: curvePath
            startX: 0
            startY: 80
            PathCurve { x: 0; y: 80 }
            PathCurve { x: 40; y: 40 }
            PathCurve { x: 80; y: 40 }
            PathCurve { x: 120; y: 80 }
            PathCurve { x: 160; y: 80 }
            PathCurve { x: 200; y: 40 }
            PathCurve { x: 240; y: 40 }
        }

        onPaint: {
            const ctx = getContext("2d")
            ctx.clearRect(0, 0, width, height)
            ctx.strokeStyle = "#ff0000"
            ctx.lineWidth = 2
            ctx.path = curvePath
            ctx.stroke()
        }
    }

    Canvas {
        id: readbackCanvas
        width: 48
        height: 48
        visible: false
    }

    Item {
        id: glyphStage
        width: 48
        height: 48
        visible: true

        Text {
            id: glyphText
            x: 8
            y: 0
            font.family: weatherFont.name
            color: "#ffffff"
        }
    }

    function test_windDirectionIconRemoved() {
        compare(typeof IconTools.getWindDirectionIconCode, "undefined")
    }

    function test_allIconsHaveMetrics() {
        const codes = IconTools.WeatherFont.codeByName
        const names = Object.keys(codes)
        verify(names.length > 0)
        for (let i = 0; i < names.length; ++i) {
            const ch = codes[names[i]]
            const m = IconTools.WeatherFont.metricsByCode[ch]
            verify(m !== undefined, "missing metrics for " + names[i])
            verify(typeof m.yMin === "number" && isFinite(m.yMin), "bad yMin for " + names[i])
            verify(typeof m.xMax === "number" && m.xMax > 0, "bad xMax for " + names[i])
        }
    }

    function test_curveTopYEdgeCases() {
        compare(IconTools.curveTopYForSpan([], 0, 10, 1), null)
        compare(IconTools.curveTopYForSpan([{ x: 10, y: 50 }], 0, 20, 1), 49)

        const flat = [{ x: 0, y: 60 }, { x: 40, y: 60 }, { x: 80, y: 60 }]
        fuzzyCompare(IconTools.curveTopYForSpan(flat, 10, 30, 1), 59, 0.01)
        // Clamping beyond endpoints stays on the curve
        fuzzyCompare(IconTools.curveTopYForSpan(flat, -20, -5, 1), 59, 0.01)
        fuzzyCompare(IconTools.curveTopYForSpan(flat, 95, 120, 1), 59, 0.01)
    }

    function test_uniformInkPaddingAcrossGlyphs() {
        compare(weatherFont.status, FontLoader.Ready)
        const sampleNames = [
            "wi-fog",
            "wi-dust",
            "wi-night-clear",
            "wi-cloudy",
            "wi-day-sunny",
            "wi-day-rain",
            "wi-day-rain-mix",
            "wi-thunderstorm",
            "wi-day-snow",
            "wi-sprinkle"
        ]
        const configs = [
            { pixelSize: 12, ascent: metrics12.ascent, padding: 6 },
            { pixelSize: 14, ascent: metrics14.ascent, padding: 8 }
        ]
        const curveTopY = 38

        for (let c = 0; c < configs.length; ++c) {
            const cfg = configs[c]
            glyphText.font.pixelSize = cfg.pixelSize
            const gaps = []

            for (let i = 0; i < sampleNames.length; ++i) {
                const name = sampleNames[i]
                const ch = IconTools.WeatherFont.codeByName[name]
                glyphText.text = ch
                glyphText.y = IconTools.iconTopYAboveCurve(
                    curveTopY, cfg.pixelSize, cfg.ascent, ch, cfg.padding)

                const result = grabItemImage(glyphStage)
                verify(result !== null, "grabToImage failed for " + name)
                const bottomInk = findBottomInkRow(result, 48, 48)
                verify(bottomInk >= 0, "no rendered pixels for " + name)
                const gap = curveTopY - (bottomInk + 1)
                gaps.push(gap)
                // Every glyph must stay well clear of the curve and match the target padding closely.
                verify(gap >= cfg.padding - 2 && gap <= cfg.padding + 2,
                       name + " @" + cfg.pixelSize + "px gap=" + gap + " expected~" + cfg.padding)
            }

            let minGap = gaps[0]
            let maxGap = gaps[0]
            for (let j = 1; j < gaps.length; ++j) {
                if (gaps[j] < minGap) minGap = gaps[j]
                if (gaps[j] > maxGap) maxGap = gaps[j]
            }
            verify((maxGap - minGap) <= 2,
                   "ink padding spread too large @" + cfg.pixelSize + "px: " + minGap + ".." + maxGap)
        }
    }

    function test_iconsClearRenderedPathCurve() {
        const pts = [
            { x: 0, y: 80 },
            { x: 40, y: 40 },
            { x: 80, y: 40 },
            { x: 120, y: 80 },
            { x: 160, y: 80 },
            { x: 200, y: 40 },
            { x: 240, y: 40 }
        ]
        curveCanvas.requestPaint()
        wait(100)
        const ctx = curveCanvas.getContext("2d")
        const img = ctx.getImageData(0, 0, curveCanvas.width, curveCanvas.height)
        const rainChar = IconTools.WeatherFont.codeByName["wi-day-rain-mix"]
        const fogChar = IconTools.WeatherFont.codeByName["wi-fog"]
        const pixelSize = 14
        const padding = 8
        const testSpans = [
            { x: 10, ch: rainChar, label: "rising-slope" },
            { x: 50, ch: rainChar, label: "overshoot-peak" },
            { x: 50, ch: fogChar, label: "overshoot-peak-fog" },
            { x: 92, ch: rainChar, label: "falling-slope" },
            { x: 170, ch: rainChar, label: "second-rise" },
            { x: 208, ch: fogChar, label: "end-flat" }
        ]

        for (let i = 0; i < testSpans.length; ++i) {
            const s = testSpans[i]
            const xEnd = s.x + IconTools.getIconWidthEm(s.ch) * pixelSize
            const computedTopY = IconTools.curveTopYForSpan(pts, s.x, xEnd, 1)
            const renderedTopY = findTopCurveRow(img, curveCanvas.width, curveCanvas.height, s.x, xEnd)
            const iconTopY = IconTools.iconTopYAboveCurve(computedTopY, pixelSize, metrics14.ascent, s.ch, padding)
            const inkBottomY = iconTopY + metrics14.ascent - IconTools.getIconBottomOffsetEm(s.ch) * pixelSize
            const clearance = renderedTopY - inkBottomY
            verify(clearance >= padding - 3,
                   s.label + " clearance=" + clearance.toFixed(2) + " renderedTopY=" + renderedTopY + " computedTopY=" + computedTopY.toFixed(2))
        }
    }

    function grabItemImage(item) {
        let done = false
        let grabbed = null
        verify(item.grabToImage(function(res) {
            grabbed = res
            done = true
        }))
        tryVerify(function() { return done }, 2000)
        return grabbed
    }

    function findBottomInkRow(grabResult, w, h) {
        tryVerify(function() { return readbackCanvas.available }, 2000)
        readbackCanvas.loadImage(grabResult.url)
        tryVerify(function() { return readbackCanvas.isImageLoaded(grabResult.url) }, 2000)
        const ctx = readbackCanvas.getContext("2d")
        ctx.clearRect(0, 0, w, h)
        ctx.drawImage(grabResult.url, 0, 0)
        const data = ctx.getImageData(0, 0, w, h).data
        let bottom = -1
        for (let y = 0; y < h; ++y) {
            for (let x = 0; x < w; ++x) {
                const a = data[(y * w + x) * 4 + 3]
                if (a > 24) {
                    bottom = y
                    break
                }
            }
        }
        readbackCanvas.unloadImage(grabResult.url)
        return bottom
    }

    function findTopCurveRow(img, w, h, xStart, xEnd) {
        const start = Math.max(0, Math.floor(xStart))
        const end = Math.min(w - 1, Math.ceil(xEnd))
        let top = h
        for (let x = start; x <= end; ++x) {
            for (let y = 0; y < h; ++y) {
                const a = img.data[(y * w + x) * 4 + 3]
                if (a > 64) {
                    if (y < top) top = y
                    break
                }
            }
        }
        return top
    }
}
