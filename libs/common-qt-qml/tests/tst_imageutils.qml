import QtQuick
import QtTest
import CommonUi
import Watchers.Native 1.0 as Native

// ImageUtils holds the QML-side geometry contract; Native.NativeImageUtils
// performs the same operations on pixels and returns base64 PNG maps.
TestCase {
    id: testCase
    name: "ImageUtils"

    function test_centerCropRectPicksTheLargestMiddleSquare() {
        const wide = ImageUtils.centerCropRect(200, 100, 100)
        compare(wide.x, 50)
        compare(wide.y, 0)
        compare(wide.width, 100)
        compare(wide.height, 100)

        const tall = ImageUtils.centerCropRect(100, 200, 120)
        compare(tall.x, 0)
        compare(tall.y, 50)
        compare(tall.width, 100)
        compare(tall.height, 100)

        compare(ImageUtils.centerCropRect(0, 100, 10), null)
        compare(ImageUtils.centerCropRect(100, 100, 0), null)
    }

    function test_deviceTargetSizeScalesByTheDevicePixelRatio() {
        const target = ImageUtils.deviceTargetSize(100, 50, 2)
        compare(target.width, 200)
        compare(target.height, 100)
        compare(target.dpr, 2)

        const single = ImageUtils.deviceTargetSize(100, 50, undefined)
        compare(single.width, 100)
        compare(single.dpr, 1)

        compare(ImageUtils.deviceTargetSize(0, 50, 1), null)
    }

    function test_scaledSizeHonoursEachAspectRatioMode() {
        const keep = ImageUtils.scaledSize(200, 100, 100, 100, Qt.KeepAspectRatio)
        compare(keep.width, 100)
        compare(keep.height, 50)

        // Covering a 1:1 target with a 2:1 image keeps the width at 200.
        const expand = ImageUtils.scaledSize(200, 100, 100, 100, Qt.KeepAspectRatioByExpanding)
        compare(expand.width, 200)
        compare(expand.height, 100)

        const ignore = ImageUtils.scaledSize(200, 100, 100, 100, Qt.IgnoreAspectRatio)
        compare(ignore.width, 100)
        compare(ignore.height, 100)
    }

    function test_fitSizeMatchesTheNativePixmapDimensions() {
        const fitted = ImageUtils.fitSize(200, 100, 100, 100, Qt.KeepAspectRatio, 2)
        compare(fitted.width, 200)
        compare(fitted.height, 100)
        compare(fitted.logicalWidth, 100)
        compare(fitted.logicalHeight, 50)
        compare(fitted.dpr, 2)
    }

    function test_sourceSizeForDecodeNeverUpscales() {
        const downscaled = ImageUtils.sourceSizeForDecode(400, 200, 100, 100, 1)
        compare(downscaled.width, 100)
        compare(downscaled.height, 50)

        const untouched = ImageUtils.sourceSizeForDecode(50, 40, 100, 100, 1)
        compare(untouched.width, 50)
        compare(untouched.height, 40)
    }

    function test_nativeBridgeDecodesAtTheRequestedSize() {
        const path = Qt.resolvedUrl("snapshots/commonui-search-highlight.png").toString()
        const result = Native.NativeImageUtils.readScaledToFit(path, 100, 100, 1)
        compare(result.ok, true)
        compare(result.width, 100)
        verify(result.height > 0 && result.height <= 100)
        verify(result.dataUrl.startsWith("data:image/png;base64,"))
    }

    function test_nativeBridgeRendersArtworkCanvases() {
        const rounded = Native.NativeImageUtils.drawRoundedImage("", 20, 20, 6, false, "#ff0000")
        compare(rounded.ok, true)
        compare(rounded.width, 20)
        compare(rounded.height, 20)

        const cropped = Native.NativeImageUtils.centerCropSquare("not-an-image", 10)
        compare(cropped.ok, false)
        verify(cropped.error.length > 0)
    }
}
