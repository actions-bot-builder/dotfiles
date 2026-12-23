import QtQuick
import CommonUi
import "../../src/qml" as App

Rectangle {
    width: 1200
    height: 8500
    color: Theme.window

    App.ComponentMatrixGallery {
        anchors.fill: parent
    }
}
