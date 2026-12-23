import QtQuick
import CommonUi
import "../../src/qml" as App

Rectangle {
    width: 1200
    height: 1000
    color: Theme.window

    App.ComponentMatrixGallery {
        anchors.fill: parent
    }
}
