import QtQuick
import QtTest
import "../contents/ui/MediaUtils.js" as MediaUtils

TestCase {
    name: "MediaUtils"

    function test_formatMediaTimeClampsInvalidValues() {
        compare(MediaUtils.formatMediaTime(0), "0:00")
        compare(MediaUtils.formatMediaTime(-5), "0:00")
        compare(MediaUtils.formatMediaTime(NaN), "0:00")
        compare(MediaUtils.formatMediaTime(Infinity), "0:00")
        compare(MediaUtils.formatMediaTime(undefined), "0:00")
        compare(MediaUtils.formatMediaTime(65.9), "1:05")
        compare(MediaUtils.formatMediaTime(3600), "1:00:00")
        compare(MediaUtils.formatMediaTime(7322), "2:02:02")
    }

    function test_formatVolumeDbHandlesInvalidAndClamps() {
        compare(MediaUtils.formatVolumeDb(0), "\u2212\u221e dB")
        compare(MediaUtils.formatVolumeDb(-1), "\u2212\u221e dB")
        compare(MediaUtils.formatVolumeDb(NaN), "\u2212\u221e dB")
        compare(MediaUtils.formatVolumeDb(undefined), "\u2212\u221e dB")
        compare(MediaUtils.formatVolumeDb(Infinity), "\u2212\u221e dB")
        compare(MediaUtils.formatVolumeDb(1), "0.0 dB")
        compare(MediaUtils.formatVolumeDb(0.5), "-6.0 dB")
        // The meter stops at -60 dB instead of running to -infinity.
        compare(MediaUtils.formatVolumeDb(0.000001), "-60.0 dB")
    }

    function test_stateLabelsDistinguishLiveFromPaused() {
        compare(MediaUtils.stateLabel(true, true), "LIVE")
        compare(MediaUtils.stateLabel(true, false), "PAUSED")
        compare(MediaUtils.stateLabel(false, true), "PLAYING")
        compare(MediaUtils.stateLabel(false, false), "PAUSED")
    }

    function test_displayTitleFallsBackToUrlOnlyWhenBlank() {
        compare(MediaUtils.displayTitle("Song", "https://example.invalid"), "Song")
        compare(MediaUtils.displayTitle("", "https://example.invalid"), "https://example.invalid")
        compare(MediaUtils.displayTitle(undefined, "https://example.invalid"), "https://example.invalid")
        compare(MediaUtils.displayTitle(null, undefined), "")
    }

    function test_subtitleCombinesArtistAndSiteOnlyForNonMpris() {
        compare(MediaUtils.subtitleText("Artist", "YouTube", false), "Artist \u00b7 YouTube")
        compare(MediaUtils.subtitleText("Artist", "YouTube", true), "Artist")
        compare(MediaUtils.subtitleText("", "YouTube", true), "YouTube")
        compare(MediaUtils.subtitleText(undefined, undefined, false), "")
        compare(MediaUtils.subtitleText("Artist", "", true), "Artist")
    }

    function test_wrapIndexIsSafeForInvalidCountsAndIndexes() {
        compare(MediaUtils.wrapIndex(-1, 5), 4)
        compare(MediaUtils.wrapIndex(5, 5), 0)
        compare(MediaUtils.wrapIndex(7, 5), 2)
        compare(MediaUtils.wrapIndex(2.9, 5), 2)
        compare(MediaUtils.wrapIndex(NaN, 5), 0)
        compare(MediaUtils.wrapIndex(3, 0), 0)
        compare(MediaUtils.wrapIndex(3, -2), 0)
        compare(MediaUtils.wrapIndex(3, NaN), 0)
        compare(MediaUtils.wrapIndex(3, undefined), 0)
    }

    function test_selectionStateClearsMissingPlayerIds() {
        let state = MediaUtils.selectionState([], "a", "a")
        compare(state.selectedIndex, 0)
        compare(state.selectedPlayerId, "")
        compare(state.volumeSliderPlayerId, "")

        state = MediaUtils.selectionState(["a", "b"], "b", "a")
        compare(state.selectedIndex, 1)
        compare(state.selectedPlayerId, "b")
        compare(state.volumeSliderPlayerId, "a")

        // A selected player at index zero must remain selected.
        state = MediaUtils.selectionState(["a", "b"], "a", "b")
        compare(state.selectedIndex, 0)
        compare(state.selectedPlayerId, "a")
        compare(state.volumeSliderPlayerId, "b")

        // Deleted players fall back to the first card without keeping stale ids.
        state = MediaUtils.selectionState(["a", "b"], "missing", "missing")
        compare(state.selectedIndex, 0)
        compare(state.selectedPlayerId, "")
        compare(state.volumeSliderPlayerId, "")

        // A volume slider can be open even when no card is selected.
        state = MediaUtils.selectionState(["a"], "", "a")
        compare(state.selectedIndex, 0)
        compare(state.selectedPlayerId, "")
        compare(state.volumeSliderPlayerId, "a")

        state = MediaUtils.selectionState(null, "a", "a", "a")
        compare(state.selectedIndex, 0)
        compare(state.selectedPlayerId, "")
        compare(state.volumeSliderPlayerId, "")
        compare(state.pipPlayerId, "")

        state = MediaUtils.selectionState(["a", "b"], "a", "", "b")
        compare(state.pipPlayerId, "b")

        state = MediaUtils.selectionState(["a"], "a", "", "b")
        compare(state.pipPlayerId, "")
    }

    function test_pipAspectRatioAndSizing() {
        verify(Math.abs(MediaUtils.pipAspectRatio(0, 0) - 16 / 9) < 0.001)
        verify(Math.abs(MediaUtils.pipAspectRatio(1920, 1080) - 16 / 9) < 0.001)
        verify(Math.abs(MediaUtils.pipAspectRatio(1080, 1920) - 9 / 16) < 0.001)
        compare(MediaUtils.pipAspectRatio(100, 1000), 0.5)
        compare(MediaUtils.pipAspectRatio(3000, 500), 2.5)

        const landscape = MediaUtils.pipAspectSize(1280, 720, 384, 240, 960, 135, 480)
        compare(landscape.width, 384)
        compare(landscape.height, 216)

        const portrait = MediaUtils.pipAspectSize(1080, 1920, 384, 240, 960, 135, 480)
        compare(portrait.width, 270)
        compare(portrait.height, 480)
    }

    function test_clampPipGeometryAndDefaultPosition() {
        const def = MediaUtils.defaultPipPosition(384, 216, 100, 50, 1920, 1080, 24)
        compare(def.x, 100 + 1920 - 384 - 24)
        compare(def.y, 50 + 1080 - 216 - 24)
        compare(def.width, 384)
        compare(def.height, 216)

        const clamped = MediaUtils.clampPipGeometry(-50, 2000, 384, 216, 100, 50, 1920, 1080, 8)
        compare(clamped.x, 108)
        compare(clamped.y, 50 + 1080 - 216 - 8)
    }

    function test_resolveScreenBoundsAvoidsVirtualDesktopOverflow() {
        // Single monitor with a 44px bottom panel keeps the panel exclusion.
        const single = MediaUtils.resolveScreenBounds(0, 0, 1920, 1080, 1920, 1036)
        compare(single.x, 0)
        compare(single.y, 0)
        compare(single.width, 1920)
        compare(single.height, 1036)

        // Dual side-by-side monitors: desktopAvailableWidth spans both screens
        // and must not be added to this monitor's virtualX.
        const rightMonitor = MediaUtils.resolveScreenBounds(1920, 0, 1920, 1080, 3840, 1036)
        compare(rightMonitor.x, 1920)
        compare(rightMonitor.y, 0)
        compare(rightMonitor.width, 1920)
        compare(rightMonitor.height, 1036)
        const rightPos = MediaUtils.defaultPipPosition(
            384, 216, rightMonitor.x, rightMonitor.y, rightMonitor.width, rightMonitor.height, 24)
        verify(rightPos.x >= rightMonitor.x)
        verify(rightPos.x + rightPos.width <= rightMonitor.x + rightMonitor.width)
        verify(rightPos.y >= rightMonitor.y)
        verify(rightPos.y + rightPos.height <= rightMonitor.y + rightMonitor.height)

        // Unequal monitor heights: desktopAvailableHeight belongs to the taller
        // monitor and must not place the PiP below the shorter screen.
        const shorterPrimary = MediaUtils.resolveScreenBounds(0, 0, 1920, 1080, 4480, 1440)
        compare(shorterPrimary.width, 1920)
        compare(shorterPrimary.height, 1080)
        const shorterPos = MediaUtils.defaultPipPosition(
            384, 216, shorterPrimary.x, shorterPrimary.y, shorterPrimary.width, shorterPrimary.height, 24)
        verify(shorterPos.x + shorterPos.width <= 1920)
        verify(shorterPos.y + shorterPos.height <= 1080)

        // Left monitor with negative virtualX stays on that monitor.
        const leftMonitor = MediaUtils.resolveScreenBounds(-1920, 0, 1920, 1080, 4480, 1440)
        compare(leftMonitor.x, -1920)
        compare(leftMonitor.width, 1920)
        compare(leftMonitor.height, 1080)
        const leftPos = MediaUtils.defaultPipPosition(
            384, 216, leftMonitor.x, leftMonitor.y, leftMonitor.width, leftMonitor.height, 24)
        verify(leftPos.x >= -1920 && leftPos.x + leftPos.width <= 0)

        // Missing dimensions fall back cleanly.
        const fallback = MediaUtils.resolveScreenBounds(undefined, NaN, 0, 0, 0, undefined)
        compare(fallback.x, 0)
        compare(fallback.y, 0)
        compare(fallback.width, 1920)
        compare(fallback.height, 1080)
    }

    function test_dragThresholdAndReleaseActionPreventRandomPlayPause() {
        verify(MediaUtils.shouldStartImmediateMove(true, true))
        verify(!MediaUtils.shouldStartImmediateMove(true, false))
        verify(!MediaUtils.shouldStartImmediateMove(false, true))
        verify(!MediaUtils.shouldStartImmediateMove(false, false))

        verify(!MediaUtils.exceedsDragThreshold(0, 0, 6))
        verify(!MediaUtils.exceedsDragThreshold(3, 4, 6))
        verify(MediaUtils.exceedsDragThreshold(5, 5, 6))
        verify(!MediaUtils.exceedsDragThreshold(NaN, 20, 10))
        verify(MediaUtils.exceedsDragThreshold(7, 0, 0))

        compare(MediaUtils.pipReleaseAction(true, false, false, false, false), "play_pause")
        compare(MediaUtils.pipReleaseAction(false, true, false, false, false), "focus")
        compare(MediaUtils.pipReleaseAction(true, false, true, false, false), "")
        compare(MediaUtils.pipReleaseAction(true, false, false, true, false), "")
        compare(MediaUtils.pipReleaseAction(true, false, false, false, true), "")
        compare(MediaUtils.pipReleaseAction(false, false, false, false, false), "")
    }

    function test_resizePipGeometryUsesStartRectAndClampsToBounds() {
        const widened = MediaUtils.resizePipGeometry(
            false, true, false, false,
            100, 100, 384, 216, 100, 0,
            1280, 720, 0, 0, 1920, 1080, 4)
        compare(widened.x, 100)
        compare(widened.y, 100)
        compare(widened.width, 484)
        verify(Math.abs(widened.height - Math.round(484 / (16 / 9))) <= 1)

        // Left-edge drag keeps the right edge anchored and clamps to screen bounds.
        const leftClamped = MediaUtils.resizePipGeometry(
            true, false, false, false,
            50, 100, 384, 216, -200, 0,
            1280, 720, 0, 0, 1920, 1080, 4)
        verify(leftClamped.x >= 4)
        compare(leftClamped.x + leftClamped.width, 50 + 384)

        // Enforces minimum width and stays inside bounds.
        const shrunk = MediaUtils.resizePipGeometry(
            false, true, false, false,
            100, 100, 384, 216, -500, 0,
            1280, 720, 0, 0, 1920, 1080, 4)
        compare(shrunk.width, 240)
        compare(shrunk.height, 135)
    }
}
