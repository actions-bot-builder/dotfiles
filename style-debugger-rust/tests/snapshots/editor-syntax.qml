import QtQuick
import "../../src/qml" as App
import CommonUi

// The Editor & Syntax tab of `apps/style-debugger`, at the C++ gallery's own canvas size
// (1200x1000), so the render is comparable with
// apps/tests/snapshots/style-debugger/editor-syntax.png.
Rectangle {
    width: 1200
    height: 1000
    color: Theme.window

    App.EditorSyntaxGallery {
        anchors.fill: parent
    }
}
