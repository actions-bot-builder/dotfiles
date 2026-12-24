import QtQuick
import QtQuick.Templates as T

// QDial: a round face on the window fill with a hairline rim, a cream needle
// from the centre and, when asked for, the tick ring QDial::notchesVisible
// draws around the whole dial.
T.Dial {
    id: control

    property bool notchesVisible: false

    implicitWidth: Tokens.sliderDialSize
    implicitHeight: Tokens.sliderDialSize

    background: Item {
        Rectangle {
            anchors.fill: parent
            radius: width / 2
            color: Theme.window
            border.width: 1
            border.color: Theme.borderSubtle
        }

        Canvas {
            id: notchCanvas
            anchors.fill: parent
            visible: control.notchesVisible
            onPaint: {
                const ctx = getContext("2d")
                ctx.reset()
                const centreX = width / 2
                const centreY = height / 2
                const outer = Math.min(width, height) / 2 - 1
                const inner = outer - 4
                ctx.strokeStyle = Theme.text
                ctx.lineWidth = 1
                ctx.lineCap = "round"
                for (let i = 0; i < 36; ++i) {
                    const angle = (i / 36) * 2 * Math.PI
                    ctx.beginPath()
                    ctx.moveTo(centreX + Math.sin(angle) * inner,
                               centreY - Math.cos(angle) * inner)
                    ctx.lineTo(centreX + Math.sin(angle) * outer,
                               centreY - Math.cos(angle) * outer)
                    ctx.stroke()
                }
            }

            Connections {
                target: control
                function onNotchesVisibleChanged() { notchCanvas.requestPaint() }
            }
        }
    }

    handle: Item {
        x: control.leftPadding
        y: control.topPadding
        width: control.availableWidth
        height: control.availableHeight

        Rectangle {
            // A needle from the centre outwards, rotated to the dial's angle.
            x: parent.width / 2 - width / 2
            y: parent.height / 2 - height
            width: 2
            height: parent.height / 2 - 8
            radius: 1
            color: control.enabled ? Theme.text : Theme.dimText
            transformOrigin: Item.Bottom
            rotation: control.angle
        }

        Rectangle {
            anchors.centerIn: parent
            width: 4
            height: 4
            radius: width / 2
            color: control.enabled ? Theme.text : Theme.dimText
        }
    }
}
