import QtQuick
import QtTest
import "../CommonUi"

TestCase {
    id: testCase
    name: "CommonUiUtilityApi"

    function test_searchTokensKeepQuotedAndEscapedTerms() {
        verify(JSON.stringify(ModelUtils.searchTokens("  A\tB\nC  "))
               === JSON.stringify(["a", "b", "c"]))
        verify(JSON.stringify(ModelUtils.searchTokens("author:\"Led Zeppelin\" album:IV"))
               === JSON.stringify(["author:led zeppelin", "album:iv"]))
        verify(JSON.stringify(ModelUtils.searchTokens("\"a \\\"b\\\" c\" back\\\\slash"))
               === JSON.stringify(["a \"b\" c", "back\\\\slash"]))
        verify(JSON.stringify(ModelUtils.searchTokens("\"open phrase "))
               === JSON.stringify(["open phrase "]))
        verify(JSON.stringify(ModelUtils.searchTokens("\"\" plain"))
               === JSON.stringify(["plain"]))
        verify(JSON.stringify(ModelUtils.searchTokens("C:\\path\"tail\\"))
               === JSON.stringify(["c:\\pathtail\\"]))
        verify(JSON.stringify(ModelUtils.searchTokens("\u00a0one\u2009two"))
               === JSON.stringify(["one", "two"]))
        verify(JSON.stringify(ModelUtils.searchTokens("one\uFEFFtwo"))
               === JSON.stringify(["one\uFEFFtwo"]))
    }

    function test_searchTokensCaseFoldCommonSpecialForms() {
        verify(JSON.stringify(ModelUtils.searchTokens("Straße ΟΣ"))
               === JSON.stringify(["straße", "οσ"]))
        verify(JSON.stringify(ModelUtils.searchTokens("ﬃ ẞ"))
               === JSON.stringify(["ﬃ", "ß"]))
    }

    function test_selectedRowsSortAndFallBackToCurrentRow() {
        verify(JSON.stringify(ModelUtils.sortedSelectedRows([2, 0, 2, -1, 8, 1], 3, 4))
               === JSON.stringify([0, 1, 2]))
        verify(JSON.stringify(ModelUtils.sortedSelectedRows([], 2, 4))
               === JSON.stringify([2]))
        verify(JSON.stringify(ModelUtils.sortedSelectedRows([0], 2, 0))
               === JSON.stringify([]))
    }

    function test_selectedRowTextsUseRoleOrExtractorAndSkipEmptyValues() {
        const rows = [
            { display: "first", upper: "FIRST" },
            { display: "", upper: "" },
            { display: "third", upper: "THIRD" }
        ]
        verify(JSON.stringify(ModelUtils.selectedRowTexts(rows, [2, 1, 0], -1))
               === JSON.stringify(["first", "third"]))
        verify(JSON.stringify(ModelUtils.selectedRowTexts(rows, [2, 0], -1, "upper"))
               === JSON.stringify(["FIRST", "THIRD"]))
        verify(JSON.stringify(ModelUtils.selectedRowTexts(rows, [2], -1, "upper",
                                                          (row, index) => index + ":" + row.upper))
               === JSON.stringify(["2:THIRD"]))
    }

    function test_copySelectedRowsTextUsesInjectedClipboardAndReturnsFalseWhenEmpty() {
        const rows = [{ display: "first" }, { display: "second" }]
        let copiedText = ""
        const copied = ModelUtils.copySelectedRowsText(
                    rows, [1, 0], -1,
                    text => { copiedText = text; return true })
        verify(copied)
        compare(copiedText, "first\nsecond")

        let called = false
        const empty = ModelUtils.copySelectedRowsText(
                    rows, [], -1,
                    text => { called = true; return true })
        verify(!empty)
        verify(!called)
    }

    function test_centerCropSquareGeometryMatchesIntegerImageCrop() {
        const wide = ImageUtils.centerCropRect(100, 40, 40)
        compare(wide.x, 30)
        compare(wide.y, 0)
        compare(wide.width, 40)
        compare(wide.height, 40)

        const tall = ImageUtils.centerCropRect(10, 20, 40)
        compare(tall.x, 0)
        compare(tall.y, 5)
        compare(tall.width, 10)
        compare(tall.height, 10)

        const capped = ImageUtils.centerCropRect(20, 10, 6)
        compare(capped.x, 7)
        compare(capped.y, 2)
        compare(capped.width, 6)
        compare(capped.height, 6)
        compare(ImageUtils.centerCropRect(0, 10, 4), null)
        compare(ImageUtils.centerCropRect(10, 10, 0), null)
    }

    function test_fitSizeAndDecodeSizeRespectAspectDprAndUpscalingRules() {
        const fitted = ImageUtils.fitSize(400, 200, 50, 50, Qt.KeepAspectRatio, 2)
        compare(fitted.width, 100)
        compare(fitted.height, 50)
        compare(fitted.logicalWidth, 50)
        compare(fitted.logicalHeight, 25)
        compare(fitted.dpr, 2)

        const expanded = ImageUtils.fitSize(400, 200, 50, 50,
                                            Qt.KeepAspectRatioByExpanding, 1)
        compare(expanded.width, 100)
        compare(expanded.height, 50)
        const ignored = ImageUtils.fitSize(400, 200, 50, 50, Qt.IgnoreAspectRatio, 1)
        compare(ignored.width, 50)
        compare(ignored.height, 50)

        const decodeLarge = ImageUtils.sourceSizeForDecode(400, 200, 50, 50, 1)
        compare(decodeLarge.width, 50)
        compare(decodeLarge.height, 25)
        const decodeSmall = ImageUtils.sourceSizeForDecode(20, 15, 50, 50, 1)
        compare(decodeSmall.width, 20)
        compare(decodeSmall.height, 15)
        compare(ImageUtils.sourceSizeForDecode(400, 200, 0, 50, 1), null)
    }

    function test_colorParsingSupportsShorthandAlphaAndClipboardText() {
        compare(ColorUtils.toHexString(ColorUtils.parseHexColor("#abc")), "#AABBCC")
        compare(ColorUtils.toHexString(ColorUtils.parseHexColor("#abcd")), "#AABBCCDD")
        compare(ColorUtils.toHexString(ColorUtils.parseHexColor("0x11223380")), "#11223380")
        compare(ColorUtils.toHexString(ColorUtils.parseHexColor("Copied: #12ab34")), "#12AB34")
        compare(ColorUtils.toHexString(ColorUtils.parseHexColor("  #112233  ")), "#112233")
        compare(ColorUtils.parseHexColor("254A5E"), null)
        compare(ColorUtils.parseHexColor("#12ab34\nnext"), null)
        compare(ColorUtils.parseHexColor("#" + "a".repeat(61)), null)
        compare(ColorUtils.toHexString(null), "")
    }

    function test_colorContrastAndAdjustmentKeepChannelsAndAlpha() {
        verify(Qt.colorEqual(ColorUtils.accessibleTextColor(Qt.rgba(20 / 255, 20 / 255, 20 / 255, 1)),
                             Qt.rgba(1, 1, 1, 1)))
        verify(Qt.colorEqual(ColorUtils.accessibleTextColor(Qt.rgba(240 / 255, 240 / 255, 240 / 255, 1)),
                             Qt.rgba(0, 0, 0, 1)))
        verify(Qt.colorEqual(ColorUtils.lighten(Qt.rgba(0, 0, 0, 128 / 255), 0.5),
                             Qt.rgba(127 / 255, 127 / 255, 127 / 255, 128 / 255)))
        verify(Qt.colorEqual(ColorUtils.darken(Qt.rgba(1, 1, 1, 0.5), 0.5),
                             Qt.rgba(127 / 255, 127 / 255, 127 / 255, 0.5)))
        verify(Qt.colorEqual(ColorUtils.lighten(Qt.rgba(0.2, 0.4, 0.6, 0.7), -1),
                             Qt.rgba(0.2, 0.4, 0.6, 0.7)))
        verify(Qt.colorEqual(ColorUtils.darken(Qt.rgba(0.2, 0.4, 0.6, 0.7), 2),
                             Qt.rgba(0, 0, 0, 0.7)))

        // The ScoreBadge ink choice: the C++ contrastTextColor() ratio rule.
        verify(Qt.colorEqual(ColorUtils.contrastTextColor(Qt.rgba(0, 0, 0, 1),
                                                         Qt.rgba(0, 0, 0, 1),
                                                         Qt.rgba(1, 1, 1, 1)),
                             Qt.rgba(1, 1, 1, 1)))
        verify(Qt.colorEqual(ColorUtils.contrastTextColor(Qt.rgba(1, 1, 1, 1),
                                                         Qt.rgba(0, 0, 0, 1),
                                                         Qt.rgba(1, 1, 1, 1)),
                             Qt.rgba(0, 0, 0, 1)))
    }

    function test_colorSquareFactoryCreatesTransparentSwatchItem() {
        const host = Qt.createQmlObject("import QtQuick\nItem { width: 40; height: 40 }",
                                        testCase, "color-square-host")
        verify(host !== null)
        const square = ColorUtils.createColorSquare(host, Qt.rgba(1, 0, 0, 0.5))
        verify(square !== null)
        compare(square.width, 22)
        compare(square.height, 22)
        compare(square.swatchRadius, 4)
        compare(square.children.length, 2)
        square.destroy()
        compare(ColorUtils.createColorSquare(host, "red", 0), null)
        compare(ColorUtils.createColorSquare(null, "red"), null)
        host.destroy()
    }
}
