import QtQuick
import CommonUi

// QToolButton's common toolbar modes, painted by the shared CommonUi.Button.
// The Standard Widgets gallery uses a regular tool button, an auto-raised
// button, and a button whose menu opens immediately when clicked.
Button {
    id: control

    enum PopupMode { NoPopup, DelayedPopup, MenuButtonPopup, InstantPopup }

    property bool autoRaise: false
    property int popupMode: 0 // NoPopup | DelayedPopup | MenuButtonPopup | InstantPopup
    property var menu: null
    property int delayedPopupInterval: 400

    compact: true
    variant: autoRaise ? "flat" : "default"

    Rectangle {
        objectName: "toolButtonAutoRaiseHoverSurface"
        anchors.fill: parent
        z: -1
        radius: control.radius
        color: control.down ? Theme.pressed : Theme.selectionHover
        visible: control.autoRaise && (control.hovered || control.down)
    }

    function openMenu() {
        if (!menu)
            return false

        if (typeof menu.open === "function") {
            menu.open()
            return true
        }
        if (typeof menu.popup === "function") {
            menu.popup()
            return true
        }
        return false
    }

    Timer {
        id: delayedPopupTimer
        interval: Math.max(0, control.delayedPopupInterval)
        repeat: false
        onTriggered: {
            if (control.down && control.popupMode === 1)
                control.openMenu()
        }
    }

    onDownChanged: {
        if (down && popupMode === 1 && menu)
            delayedPopupTimer.start()
        else
            delayedPopupTimer.stop()
    }

    Connections {
        target: control
        function onClicked() {
            if (!control.menu)
                return
            if (control.popupMode === 3)
                control.openMenu()
        }
    }

    // QToolButton::MenuButtonPopup reserves a separate arrow hit target while
    // leaving the main face as an ordinary action button.
    Label {
        anchors.right: parent.right
        anchors.rightMargin: Tokens.space4
        anchors.verticalCenter: parent.verticalCenter
        visible: control.popupMode === 2 && !!control.menu
        text: "▾"
        color: control.ink
        font.family: control.font.family
        font.pixelSize: control.font.pixelSize
        z: 2
    }

    MouseArea {
        objectName: "toolButtonMenuArrowHitTarget"
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        width: Math.min(parent.width, Math.max(parent.height, 24))
        visible: control.popupMode === 2 && !!control.menu
        acceptedButtons: Qt.LeftButton
        cursorShape: Qt.PointingHandCursor
        z: 3
        onClicked: control.openMenu()
    }
}
