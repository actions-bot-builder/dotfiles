pragma ComponentBehavior: Bound

import QtQuick

Item {
    id: control

    property alias text: editor.text
    property alias placeholderText: editor.placeholderText
    property alias textArea: editor
    property int preferredHeight: 140
    property int minimumHeight: 80
    property int maximumHeight: 520
    property bool readOnly: false
    property bool resizeEnabled: true

    implicitWidth: 240
    implicitHeight: preferredHeight
    height: preferredHeight

    function clampHeight(value) {
        return Math.max(minimumHeight, Math.min(maximumHeight, Math.round(value)))
    }

    Rectangle {
        id: editorFrame

        anchors.left: parent.left
        anchors.top: parent.top
        anchors.right: parent.right
        anchors.bottom: control.resizeEnabled ? resizeHandle.top : parent.bottom
        radius: Theme.cardRadius
        color: Theme.surface
        border.width: 1
        border.color: editor.activeFocus ? Theme.accent : Theme.borderSubtle

        TextArea {
            id: editor

            anchors.fill: parent
            anchors.leftMargin: Theme.space8
            anchors.rightMargin: Theme.space8
            anchors.topMargin: Theme.space6
            anchors.bottomMargin: Theme.space6
            readOnly: control.readOnly
            selectByMouse: true
            Accessible.name: qsTr("Multiline text")
        }
    }

    Item {
        id: resizeHandle

        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        height: 8
        visible: control.resizeEnabled

        Rectangle {
            anchors.fill: parent
            color: Theme.surface
        }

        Canvas {
            anchors.fill: parent

            onPaint: {
                const ctx = getContext("2d")
                ctx.reset()
                const centerX = width / 2 + 0.5
                const centerY = Math.floor((height - 1) / 2) + 0.5
                const gapHalf = 9
                ctx.strokeStyle = Theme.border
                ctx.lineWidth = 1
                ctx.beginPath()
                if (centerX - gapHalf > 0) {
                    ctx.moveTo(0, centerY)
                    ctx.lineTo(centerX - gapHalf, centerY)
                }
                if (centerX + gapHalf < width) {
                    ctx.moveTo(centerX + gapHalf, centerY)
                    ctx.lineTo(width, centerY)
                }
                ctx.stroke()
                ctx.fillStyle = Theme.accentHover
                for (let dot = -1; dot <= 1; ++dot) {
                    ctx.beginPath()
                    ctx.arc(centerX + dot * 3, centerY, 1, 0, Math.PI * 2)
                    ctx.fill()
                }
            }
        }

        MouseArea {
            id: gripArea

            anchors.fill: parent
            acceptedButtons: Qt.LeftButton
            cursorShape: Qt.SizeVerCursor
            Accessible.name: qsTr("Resize text area")
            Accessible.role: Accessible.Grip

            property real startHeight: control.height
            property real startPointerY: 0

            onPressed: mouse => {
                startHeight = control.height
                startPointerY = resizeHandle.mapToItem(control, mouse.x, mouse.y).y
            }
            onPositionChanged: mouse => {
                if (!pressed)
                    return
                const pointerY = resizeHandle.mapToItem(control, mouse.x, mouse.y).y
                control.preferredHeight = control.clampHeight(startHeight + pointerY - startPointerY)
            }
        }
    }
}
