// Legacy QML/JS keeps var declarations in block scope; changing to let would alter closure semantics.
// qmllint disable block-scope-var-declaration
import QtQuick
import QtTest
import CommonUi 1.0 as Shared

TestCase {
    name: "SharedCommonUi"

    function test_sharedThemeProvidesDesignTokens() {
        verify(Shared.Theme.accent !== undefined)
        verify(Shared.Theme.padding > 0)
    }

    function test_sharedControlsCompileFromTheLinkedModule() {
        var controls = ["Button", "CheckBox", "ComboBox", "ScrollBar",
                        "TextArea", "TextField", "ToolTip"]
        for (var i = 0; i < controls.length; i++) {
            var component = Qt.createComponent("CommonUi", controls[i])
            compare(component.status, Component.Ready,
                    controls[i] + ": " + component.errorString())
        }
    }
}
