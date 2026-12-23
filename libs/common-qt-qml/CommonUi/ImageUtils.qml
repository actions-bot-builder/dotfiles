pragma Singleton

import QtQuick

// Geometry helpers for Qt Quick images. Pixel decoding and QImage/QPixmap
// allocation remain owned by Qt Quick's Image item, which can use sourceSize
// to request a scaled decode without exposing a full-resolution buffer to JS.
QtObject {
    function validSize(width, height) {
        return Number.isFinite(Number(width)) && Number(width) > 0
                && Number.isFinite(Number(height)) && Number(height) > 0
    }

    function centerCropRect(imageWidth, imageHeight, sidePx) {
        const width = Math.floor(Number(imageWidth))
        const height = Math.floor(Number(imageHeight))
        const limit = Math.floor(Number(sidePx))
        if (!validSize(width, height) || !Number.isFinite(limit) || limit <= 0)
            return null
        const side = Math.min(width, height, limit)
        return {
            x: Math.floor((width - side) / 2),
            y: Math.floor((height - side) / 2),
            width: side,
            height: side
        }
    }

    function deviceTargetSize(targetWidth, targetHeight, dpr) {
        if (!validSize(targetWidth, targetHeight))
            return null
        const ratio = Number.isFinite(Number(dpr)) && Number(dpr) > 0 ? Number(dpr) : 1
        return {
            width: Math.max(1, Math.floor(Number(targetWidth) * ratio + 0.5)),
            height: Math.max(1, Math.floor(Number(targetHeight) * ratio + 0.5)),
            dpr: ratio
        }
    }

    function scaledSize(sourceWidth, sourceHeight, targetWidth, targetHeight, mode) {
        if (!validSize(sourceWidth, sourceHeight)
                || !validSize(targetWidth, targetHeight)) {
            return null
        }

        const width = Math.floor(Number(sourceWidth))
        const height = Math.floor(Number(sourceHeight))
        const targetW = Math.floor(Number(targetWidth))
        const targetH = Math.floor(Number(targetHeight))
        if (mode === Qt.IgnoreAspectRatio)
            return { width: targetW, height: targetH }

        const widthScale = targetW / width
        const heightScale = targetH / height
        const scale = mode === Qt.KeepAspectRatioByExpanding
                      ? Math.max(widthScale, heightScale)
                      : Math.min(widthScale, heightScale)
        return {
            width: Math.max(1, Math.floor(width * scale + 0.5)),
            height: Math.max(1, Math.floor(height * scale + 0.5))
        }
    }

    // Pixel dimensions used by ImageUtils::fitToSize() before assigning the
    // requested DPR to the returned pixmap.
    function fitSize(sourceWidth, sourceHeight, targetWidth, targetHeight, mode, dpr) {
        const target = deviceTargetSize(targetWidth, targetHeight, dpr)
        if (target === null)
            return null
        const pixels = scaledSize(sourceWidth, sourceHeight, target.width, target.height, mode)
        if (pixels === null)
            return null
        return {
            width: pixels.width,
            height: pixels.height,
            logicalWidth: pixels.width / target.dpr,
            logicalHeight: pixels.height / target.dpr,
            dpr: target.dpr
        }
    }

    // Closest QML equivalent to QImageReader::setScaledSize() in
    // readScaledToFit(). Bind the result to Image.sourceSize; Qt Quick then
    // performs the decode and avoids constructing a full-size JS image buffer.
    function sourceSizeForDecode(sourceWidth, sourceHeight, targetWidth, targetHeight, dpr) {
        if (!validSize(sourceWidth, sourceHeight))
            return null
        const source = {
            width: Math.floor(Number(sourceWidth)),
            height: Math.floor(Number(sourceHeight))
        }
        const target = deviceTargetSize(targetWidth, targetHeight, dpr)
        if (target === null)
            return null
        if (source.width <= target.width && source.height <= target.height)
            return source
        return scaledSize(source.width, source.height, target.width, target.height,
                          Qt.KeepAspectRatio)
    }
}
