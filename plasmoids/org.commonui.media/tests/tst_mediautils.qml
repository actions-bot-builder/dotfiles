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
}
