pragma Singleton

import QtQuick

// Pure QML port of CommonQt::getTagStyle(). Tag colour selection is display
// logic: keep it in the shared QML module so Plasma and QtBridge clients use
// the same deterministic palette without loading native code.
QtObject {
    function unsigned(value) {
        return value >>> 0
    }

    function add64(left, right) {
        const lowSum = left.low + right.low
        return {
            high: unsigned(left.high + right.high + (lowSum >= 4294967296 ? 1 : 0)),
            low: unsigned(lowSum)
        }
    }

    function xor64(left, right) {
        return {
            high: unsigned(left.high ^ right.high),
            low: unsigned(left.low ^ right.low)
        }
    }

    function shiftRight64(value, count) {
        if (count <= 0)
            return { high: value.high, low: value.low }
        if (count >= 64)
            return { high: 0, low: 0 }
        if (count >= 32)
            return { high: 0, low: unsigned(value.high >>> (count - 32)) }
        return {
            high: unsigned(value.high >>> count),
            low: unsigned((value.low >>> count) | (value.high << (32 - count)))
        }
    }

    function multiply32(left, right) {
        const leftLow = left & 0xffff
        const leftHigh = left >>> 16
        const rightLow = right & 0xffff
        const rightHigh = right >>> 16
        const lowProduct = leftLow * rightLow
        const crossProduct = leftHigh * rightLow + leftLow * rightHigh
        const lowWithCross = lowProduct + (crossProduct & 0xffff) * 65536
        return {
            low: unsigned(lowWithCross),
            high: unsigned(leftHigh * rightHigh + Math.floor(crossProduct / 65536)
                            + Math.floor(lowWithCross / 4294967296))
        }
    }

    function multiply64(left, right) {
        const lowProduct = multiply32(left.low, right.low)
        return {
            high: unsigned(lowProduct.high
                           + Math.imul(left.high, right.low)
                           + Math.imul(left.low, right.high)),
            low: lowProduct.low
        }
    }

    function utf8Bytes(text) {
        const bytes = []
        for (let index = 0; index < text.length; ++index) {
            let code = text.charCodeAt(index)
            if (code >= 0xd800 && code <= 0xdbff && index + 1 < text.length) {
                const low = text.charCodeAt(index + 1)
                if (low >= 0xdc00 && low <= 0xdfff) {
                    code = 0x10000 + ((code - 0xd800) << 10) + (low - 0xdc00)
                    ++index
                }
            }
            if (code <= 0x7f) {
                bytes.push(code)
            } else if (code <= 0x7ff) {
                bytes.push(0xc0 | (code >>> 6), 0x80 | (code & 0x3f))
            } else if (code <= 0xffff) {
                bytes.push(0xe0 | (code >>> 12), 0x80 | ((code >>> 6) & 0x3f), 0x80 | (code & 0x3f))
            } else {
                bytes.push(0xf0 | (code >>> 18), 0x80 | ((code >>> 12) & 0x3f),
                           0x80 | ((code >>> 6) & 0x3f), 0x80 | (code & 0x3f))
            }
        }
        return bytes
    }

    function hashSlot(tag) {
        let hash = { high: 0xcbf29ce4, low: 0x84222325 }
        const bytes = utf8Bytes(String(tag).trim().toUpperCase())
        const fnvPrime = { high: 0x00000100, low: 0x000001b3 }
        for (let i = 0; i < bytes.length; ++i) {
            hash.low = unsigned(hash.low ^ bytes[i])
            hash = multiply64(hash, fnvPrime)
        }

        hash = add64(hash, { high: 0x9e3779b9, low: 0x7f4a7c15 })
        hash = multiply64(xor64(hash, shiftRight64(hash, 30)),
                          { high: 0xbf58476d, low: 0x1ce4e5b9 })
        hash = multiply64(xor64(hash, shiftRight64(hash, 27)),
                          { high: 0x94d049bb, low: 0x133111eb })
        hash = xor64(hash, shiftRight64(hash, 31))
        return hash.low & 15
    }

    function hsv(color) {
        const red = Math.round(color.r * 255)
        const green = Math.round(color.g * 255)
        const blue = Math.round(color.b * 255)
        const maximum = Math.max(red, green, blue)
        const minimum = Math.min(red, green, blue)
        const delta = maximum - minimum
        let hue = 0
        if (delta !== 0) {
            if (maximum === red)
                hue = 60 * (((green - blue) / delta) % 6)
            else if (maximum === green)
                hue = 60 * ((blue - red) / delta + 2)
            else
                hue = 60 * ((red - green) / delta + 4)
            if (hue < 0)
                hue += 360
        }
        return {
            hue: hue,
            saturation: maximum === 0 ? 0 : Math.round(delta * 255 / maximum),
            value: maximum
        }
    }

    function mix(base, tint, amount) {
        const baseRed = Math.round(base.r * 255)
        const baseGreen = Math.round(base.g * 255)
        const baseBlue = Math.round(base.b * 255)
        const tintRed = Math.round(tint.r * 255)
        const tintGreen = Math.round(tint.g * 255)
        const tintBlue = Math.round(tint.b * 255)
        return Qt.rgba(Math.round(baseRed + amount * (tintRed - baseRed)) / 255,
                       Math.round(baseGreen + amount * (tintGreen - baseGreen)) / 255,
                       Math.round(baseBlue + amount * (tintBlue - baseBlue)) / 255, 1)
    }

    function hueDistance(left, right) {
        const delta = Math.abs(left - right) % 360
        return delta > 180 ? 360 - delta : delta
    }

    function accents() {
        return [
            { fill: Theme.success, border: Theme.success, text: Theme.successHover, tint: 0.32 },
            { fill: Theme.accent, border: Theme.accent, text: Theme.accentText, tint: 0.35 },
            { fill: Theme.warning, border: Theme.warningBorder, text: Theme.warning, tint: 0.30 },
            { fill: Theme.violet, border: Theme.violet, text: Qt.lighter(Theme.violet, 1.12), tint: 0.35 },
            { fill: Theme.teal, border: Theme.teal, text: Theme.info, tint: 0.32 },
            { fill: Theme.rose, border: Theme.rose, text: Qt.lighter(Theme.rose, 1.12), tint: 0.32 },
            { fill: Theme.info, border: Theme.info, text: Qt.lighter(Theme.info, 1.08), tint: 0.32 },
            { fill: Theme.orange, border: Theme.orange, text: Qt.lighter(Theme.orange, 1.08), tint: 0.30 }
        ]
    }

    function style(tag) {
        const slot = hashSlot(tag)
        const slotHue = (slot % 8) * (360 / 8)
        const lighterShade = slot >= 8
        const palette = accents()
        let nearest = palette[0]
        let nearestHue = hsv(nearest.fill).hue
        for (let i = 1; i < palette.length; ++i) {
            const candidateHue = hsv(palette[i].fill).hue
            if (hueDistance(slotHue, candidateHue) < hueDistance(slotHue, nearestHue)) {
                nearest = palette[i]
                nearestHue = candidateHue
            }
        }

        const source = hsv(nearest.fill)
        const fill = Qt.hsva(slotHue / 360, source.saturation / 255, source.value / 255, 1)
        const tint = Math.min(1, nearest.tint + (lighterShade ? 0.16 : 0))
        return {
            background: mix(Theme.window, fill, tint),
            border: nearest.border,
            text: lighterShade ? Qt.lighter(nearest.text, 1.15) : nearest.text
        }
    }

    function background(tag) { return style(tag).background }
    function border(tag) { return style(tag).border }
    function text(tag) { return style(tag).text }
}
