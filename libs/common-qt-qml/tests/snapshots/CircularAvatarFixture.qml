import QtQuick
import CommonUi

Rectangle {
    width: 116
    height: 64
    color: Theme.window

    Row {
        x: 4
        y: 20
        spacing: 4

        Repeater {
            model: 4

            delegate: CircularAvatar {
                width: 25
                height: 25
                source: Qt.resolvedUrl("circular-avatar.svg")
                borderWidth: 1
                borderColor: Theme.accent
            }
        }
    }
}
