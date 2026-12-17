import QtQuick
import "../../src/qml" as App
import CommonUi

// The Dialogs & Toasts tab of `apps/style-debugger`, at the C++ gallery's own
// canvas size (1200x1000), so the render is comparable with
// apps/tests/snapshots/style-debugger/dialogs-toasts.png.
Rectangle {
    width: 1200
    height: 1000
    color: Theme.window

    App.DialogsToastsGallery {
        anchors.fill: parent
    }
}
