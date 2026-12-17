import QtQuick
import CommonUi
import "../../src/qml" as App

// The standard C++ comparison canvas cuts off immediately after the SearchBar
// group begins. This taller view keeps the actual gallery loaders and row
// sizing, while exposing the grammar, help, history and filter previews to the
// QML baseline regression check.
Rectangle {
    width: 1200
    height: 1500
    color: Theme.window

    App.ComponentMatrixGallery {
        anchors.fill: parent
    }
}
