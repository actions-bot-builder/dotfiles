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
