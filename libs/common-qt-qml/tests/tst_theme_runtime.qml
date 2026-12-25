import QtQuick
import QtTest
import CommonUi
import Watchers.Native 1.0 as Native
import CommonUi.ThemeBridge 1.0 as Bridge

TestCase {
    id: testCase
    name: "ThemeRuntime"

    property string themePath: store.configPath("commonui", "theme.json")
    property var originalTheme: ({})
    property bool hadOriginalTheme: false

    Native.NativeJsonStore {
        id: store
    }

    function init() {
        const result = store.readObjectResult(themePath)
        hadOriginalTheme = result.ok
        originalTheme = result.ok ? result.value : ({})
    }

    function cleanup() {
        store.writeObjectResult(themePath, originalTheme)
        const colors = originalTheme.colors || ({})
        const expected = colors.surface === undefined
                       ? Tokens.colorSurfaceDefault.toString() : colors.surface
        tryVerify(() => Theme.surface.toString() === expected)
    }

    Button { id: action; compact: true; variant: "primary" }
    TextField { id: field; compact: true }

    function test_contrastRatioIsSymmetric() {
        compare(Theme.colorContrastRatio("#000000", "#ffffff"), 21)
        compare(Theme.colorContrastRatio("#ffffff", "#000000"), 21)
        compare(Theme.colorContrastRatio("#163027", "#163027"), 1)
    }

    function test_everyDeclaredButtonVariantHasNativeColors() {
        const variants = Bridge.NativeTheme.buttonVariants
        compare(Object.keys(variants).length, Theme.contractButtonVariants.length)
        for (const name of Theme.contractButtonVariants) {
            verify(variants[name] !== undefined, "Missing button variant: " + name)
            verify(variants[name].rest !== undefined)
            verify(variants[name].hover !== undefined)
            verify(variants[name].ink !== undefined)
        }
    }

    function test_controlsFollowSharedStateAndGeometry() {
        const result = store.writeObjectResult(themePath, {
            colors: { accent: "#111122", text: "#fafafa", "on-accent": "#101010",
                      "danger-hover": "#edabcd", elevated: "#122345" },
            corner_radius_px: 9, control_height_px: 35
        })
        verify(result.ok, result.error)
        tryCompare(action, "implicitHeight", 35)
        compare(field.implicitHeight, 35)
        compare(action.radius, Theme.smallRadius)
        compare(field.frameRadius, 9)
        tryVerify(() => action.restFill.toString() === "#111122")
        compare(action.ink, Theme.text)
        action.down = true
        compare(action.fillColor.toString(),
                Qt.darker(action.restFill, 1.15).toString())
        compare(action.ink, Theme.contrast(action.fillColor))
        action.down = false
        action.checked = true
        compare(action.fillColor, Theme.selection)
        action.checked = false
        action.enabled = false
        compare(action.fillColor, Theme.window)
        action.enabled = true
        field.validation = "error"
        compare(field.underlineColor.toString(), "#edabcd")
        field.enabled = false
        compare(field.fillColor.toString(), "#122345")
        compare(field.underlineColor.a, 0)
        field.enabled = true
        field.validation = "none"
    }

    function test_rowHoverOverrideKeepsSharedAlpha() {
        const result = store.writeObjectResult(themePath, {
            colors: { "row-hover": "#ff123456" }
        })
        verify(result.ok, result.error)
        tryVerify(() => Math.round(Theme.rowHover.r * 255) === 0x12)
        compare(Math.round(Theme.rowHover.g * 255), 0x34)
        compare(Math.round(Theme.rowHover.b * 255), 0x56)
        compare(Math.round(Theme.rowHover.a * 255),
                Math.round(Tokens.colorSurfaceRowHover.a * 255))
    }

    function test_defaultScoreBoundariesMatchWidgets() {
        const result = store.writeObjectResult(themePath, { score_colors: {} })
        verify(result.ok, result.error)
        tryVerify(() => Theme.runtimeScoreColors.length === 0)
        compare(Theme.scoreColor(-1), Theme.elevated)
        compare(Theme.scoreColor(0), Theme.elevated)
        compare(Theme.scoreColor(2.4), Qt.color(Tokens.colorScoreLow))
        compare(Theme.scoreColor(5.9), Qt.color(Tokens.colorScoreLow))
        compare(Theme.scoreColor(6), Qt.color(Tokens.colorScoreMid))
        compare(Theme.scoreColor(7.49), Qt.color(Tokens.colorScoreMid))
        compare(Theme.scoreColor(7.5), Qt.color(Tokens.colorScoreGood))
        compare(Theme.scoreColor(7.99), Qt.color(Tokens.colorScoreGood))
        compare(Theme.scoreColor(8), Qt.color(Tokens.colorScoreHigh))
        compare(Theme.scoreColor(8.99), Qt.color(Tokens.colorScoreHigh))
        compare(Theme.scoreColor(9), Qt.color(Tokens.colorScoreExcellent))
        compare(Theme.scoreColor(9.99), Qt.color(Tokens.colorScoreExcellent))
        compare(Theme.scoreColor(10), Qt.color(Tokens.colorScoreExceptional))
        verify(Theme.scoreColor(5.9).toString() !== Theme.danger.toString())
        verify(Theme.scoreColor(6).toString() !== Theme.danger.toString())
    }

    function test_typeScaleMatchesSharedTokens() {
        let result = store.writeObjectResult(themePath, { base_font_px: 16 })
        verify(result.ok, result.error)
        tryCompare(Theme, "fontSize", 16)
        compare(Theme.xxsFontSize, 13)
        compare(Theme.xsFontSize, 14)
        compare(Theme.smFontSize, 15)
        compare(Theme.mdFontSize, 17)
        compare(Theme.titleFontSize, 18)
        compare(Theme.lgFontSize, 19)
        compare(Theme.xlFontSize, 23)
        compare(Theme.xxlFontSize, 27)
        compare(Theme.resolveTokens("@font-2xs @font-sm @font-base @font-2xl"),
                "13px 15px 16px 27px")

        result = store.writeObjectResult(themePath, { base_font_px: 9 })
        verify(result.ok, result.error)
        tryCompare(Theme, "fontSize", 9)
        compare(Theme.xxsFontSize, 9)
        compare(Theme.xxlFontSize, 20)
        compare(Theme.resolveTokens("@font-2xs"), "9px")
    }

    function test_sharedColorScoreAndMetricOverridesReloadLive() {
        const result = store.writeObjectResult(themePath, {
            colors: {
                surface: "#123456",
                text: "#abcdef",
                "button-surface": "#654321"
            },
            score_colors: {
                "8": "#112233",
                "9": "#445566"
            },
            base_font_px: 16,
            hint_indent_px: 23,
            corner_radius_px: 17,
            control_height_px: 32,
            table_row_height_px: 42,
            code_font_px: 21
        })
        verify(result.ok, result.error)

        tryVerify(() => Theme.surface.toString() === "#123456")
        tryVerify(() => Theme.text.toString() === "#abcdef")
        compare(Theme.button, Tokens.colorSurfaceButton)
        compare(Theme.scoreColor(8.5).toString(), "#112233")
        compare(Theme.scoreColor(9.5).toString(), "#445566")
        tryCompare(Theme, "fontSize", 16)
        tryCompare(Theme, "hintIndent", 23)
        tryCompare(Theme, "radius", 17)
        tryCompare(Theme, "controlHeight", 32)
        tryCompare(Theme, "tableRowHeight", 42)
        tryCompare(Theme, "codeFontSize", 21)
    }
}
