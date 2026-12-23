import QtQuick
import QtQuick.Templates as T

T.ProgressBar {
    id: control

    implicitHeight: 8

    background: Rectangle {
        implicitHeight: 8
        radius: height / 2
        color: Theme.button
    }

    contentItem: Item {
        Rectangle {
            width: control.indeterminate ? 0 : control.visualPosition * parent.width
            height: parent.height
            radius: height / 2
            visible: !control.indeterminate
            color: Theme.accent
        }

        Rectangle {
            id: indeterminateChunk

            visible: control.indeterminate
            width: parent.width * 0.3
            height: parent.height
            radius: height / 2
            color: Theme.accent

            NumberAnimation on x {
                from: -indeterminateChunk.width
                to: control.width
                duration: 1200
                loops: Animation.Infinite
                running: control.indeterminate && control.visible
            }
        }
    }
}
