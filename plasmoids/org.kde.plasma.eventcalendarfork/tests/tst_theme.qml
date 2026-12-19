import QtQuick
import QtTest
import "../../common-ui" as Shared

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
            var component = Qt.createComponent("../../common-ui/" + controls[i] + ".qml")
            compare(component.status, Component.Ready,
                    controls[i] + ": " + component.errorString())
        }
    }
}
