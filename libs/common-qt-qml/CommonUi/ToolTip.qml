import QtQuick
import QtQuick.Templates as T

T.ToolTip {
    id: control

    property bool active: false

    delay: 500
    padding: 6

    Timer {
        id: delayTimer
        interval: Math.max(0, control.delay)
        repeat: false
        onTriggered: {
            if (control.active && control.text.length > 0)
                control.open()
        }
    }

    onActiveChanged: {
        if (active && text.length > 0) {
            if (delay > 0)
                delayTimer.restart()
            else
                control.open()
        } else {
            delayTimer.stop()
            control.close()
        }
    }

    contentItem: Text {
        text: control.text
        textFormat: Text.PlainText
        font.family: Theme.fontFamily
        font.pixelSize: Theme.smallFontSize
        font.weight: Theme.fontWeight
        color: Theme.text
        wrapMode: Text.WordWrap
    }

    background: Rectangle {
        color: Theme.surface
        border.width: 1
        border.color: Theme.border
        radius: Theme.smallRadius
    }
}
