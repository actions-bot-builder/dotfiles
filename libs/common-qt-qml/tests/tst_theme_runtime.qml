import QtQuick
import QtTest
import CommonUi
import Watchers.Native 1.0 as Native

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
        compare(action.fillColor, Qt.darker(action.restFill, 1.15))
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
