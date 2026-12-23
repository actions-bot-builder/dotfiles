import QtQuick
import QtTest
import CommonUi
import Watchers.Native 1.0 as NativeBridge

TestCase {
    id: testCase
    name: "ColorPickerPopup"

    property var fakeRecentColors: []

    ColorPickerPopup {
        id: picker
        historyStore: fakeColorHistory
    }

    ColorField {
        id: colorFieldDefaults
    }

    QtObject {
        id: fakeColorHistory
        property bool failWrites: false

        function customColors() {
            return testCase.fakeRecentColors.slice()
        }

        function rememberCustomColor(colorValue) {
            if (failWrites)
                return false
            const value = picker.colorToHex(colorValue)
            const next = testCase.fakeRecentColors.filter(item => item !== value)
            next.unshift(value)
            testCase.fakeRecentColors = next.slice(0, 16)
            return true
        }
    }

    function init() {
        fakeRecentColors = []
        fakeColorHistory.failWrites = false
        picker.close()
        picker.historyStore = fakeColorHistory
        picker.maximumRecentColors = 16
        picker.loadedRecentColors = false
    }

    function findNamedChild(item, name) {
        if (!item || item.children === undefined)
            return null
        for (let i = 0; i < item.children.length; ++i) {
            const child = item.children[i]
            if (child.objectName === name)
                return child
            const nested = findNamedChild(child, name)
            if (nested !== null)
                return nested
        }
        return null
    }

    function openPicker() {
        picker.close()
        picker.alphaEnabled = true
        picker.maximumRecentColors = 16
        picker.recentColors = []
        picker.loadedRecentColors = false
        fakeRecentColors = []
        fakeColorHistory.failWrites = false
        picker.historyStore = fakeColorHistory
        picker.initialColor = Theme.accent
        picker.open()
        tryVerify(() => picker.opened)
    }

    function test_rgbHsvAndAlphaFieldsStaySynchronized() {
        openPicker()
        const red = findNamedChild(picker.contentItem, "colorRedInput")
        const green = findNamedChild(picker.contentItem, "colorGreenInput")
        const blue = findNamedChild(picker.contentItem, "colorBlueInput")
        const hue = findNamedChild(picker.contentItem, "colorHueInput")
        const saturation = findNamedChild(picker.contentItem, "colorSaturationInput")
        const value = findNamedChild(picker.contentItem, "colorValueInput")
        const alpha = findNamedChild(picker.contentItem, "colorAlphaInput")
        verify(red && green && blue && hue && saturation && value && alpha)

        picker.setColor(Qt.rgba(18 / 255, 52 / 255, 86 / 255, 128 / 255))
        compare(red.value, 18)
        compare(green.value, 52)
        compare(blue.value, 86)
        compare(hue.value, 210)
        compare(saturation.value, Math.round(picker.saturation * 255))
        compare(value.value, Math.round(picker.hsvValue * 255))
        compare(alpha.value, 128)

        picker.setRgbChannels(255, 0, 128)
        compare(picker.colorToHex(picker.selectedColor), "#FF008080")
        compare(red.value, 255)
        compare(green.value, 0)
        compare(blue.value, 128)
        compare(alpha.value, 128)

        picker.setHsvChannels(120, 255, 255)
        compare(picker.colorToHex(picker.selectedColor), "#00FF0080")
        compare(hue.value, 120)
        compare(saturation.value, 255)
        compare(value.value, 255)

        picker.setAlphaChannel(64)
        compare(picker.colorToHex(picker.selectedColor), "#00FF0040")
        compare(alpha.value, 64)
        picker.close()
    }

    function test_rgbSpinValueModificationUpdatesSelectedColor() {
        openPicker()
        const red = findNamedChild(picker.contentItem, "colorRedInput")
        verify(red !== null)
        picker.setColor(Qt.rgba(18 / 255, 52 / 255, 86 / 255, 1))

        red.value = 200
        red.valueModified()

        compare(red.value, 200)
        compare(picker.colorToHex(picker.selectedColor), "#C83456")

        const alpha = findNamedChild(picker.contentItem, "colorAlphaInput")
        verify(alpha !== null)
        alpha.value = 64
        alpha.valueModified()
        compare(picker.colorToHex(picker.selectedColor), "#C8345640")
        picker.close()
    }

    function test_recentColorsAreUniqueNewestFirstAndCapped() {
        openPicker()
        picker.maximumRecentColors = 2
        picker.rememberColor(Qt.rgba(17 / 255, 34 / 255, 51 / 255, 1))
        picker.rememberColor(Qt.rgba(68 / 255, 85 / 255, 102 / 255, 1))
        picker.rememberColor(Qt.rgba(17 / 255, 34 / 255, 51 / 255, 1))
        compare(picker.recentColors, ["#112233", "#445566"])
        picker.close()
    }

    function test_recentColorsLoadFromSharedHistoryBackend() {
        fakeRecentColors = ["#112233", "#445566"]
        picker.loadedRecentColors = false
        picker.open()
        tryVerify(() => picker.opened)
        compare(picker.recentColors, ["#112233", "#445566"])
        picker.close()
    }

    function test_nativeHistoryUsesCommonQtCacheFile() {
        const path = NativeBridge.NativeColorHistory.storePath()
        verify(path.endsWith("/common-qt/custom-colors.json"))
    }

    function test_historyFailureStillKeepsSelectionVisible() {
        openPicker()
        fakeColorHistory.failWrites = true
        let failure = ""
        picker.persistenceFailed.connect(error => failure = error)
        const value = Qt.rgba(17 / 255, 34 / 255, 51 / 255, 1)
        verify(!picker.rememberColor(value))
        compare(picker.recentColors, ["#112233"])
        verify(failure.length > 0)
        picker.close()
    }

    function test_disablingAlphaKeepsColorOpaque() {
        openPicker()
        const alpha = findNamedChild(picker.contentItem, "colorAlphaInput")
        verify(alpha !== null)

        picker.alphaEnabled = false
        picker.setColor(Qt.rgba(17 / 255, 34 / 255, 51 / 255, 64 / 255))
        compare(picker.selectedColor.a, 1)
        compare(alpha.value, 255)
        verify(!alpha.visible)
        picker.close()
    }
}
