pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls as QQC
import Watchers.Native 1.0 as NativeBridge

Item {
    id: control

    property var target: null
    property var suggestions: []
    property int currentIndex: -1
    property int maximumVisibleItems: 8

    readonly property bool popupVisible: popup.opened

    onTargetChanged: Qt.callLater(refresh)
    onEnabledChanged: {
        if (!enabled)
            popup.close()
    }

    function refresh() {
        if (!enabled || !target || target.text.length === 0) {
            suggestions = []
            currentIndex = -1
            popup.close()
            return
        }

        const values = NativeBridge.NativeShell.completePath(target.text)
        suggestions = Array.from(values || [])
        currentIndex = suggestions.length > 0 ? 0 : -1
        if (suggestions.length > 0)
            popup.open()
        else
            popup.close()
    }

    function accept(index) {
        if (!target || index < 0 || index >= suggestions.length)
            return false
        target.text = String(suggestions[index])
        target.cursorPosition = target.text.length
        target.forceActiveFocus()
        popup.close()
        if (target.text.endsWith("/") || target.text.endsWith("\\"))
            refresh()
        return true
    }

    function moveSelection(delta) {
        if (suggestions.length === 0)
            return
        currentIndex = (currentIndex + delta + suggestions.length) % suggestions.length
        list.currentIndex = currentIndex
        list.positionViewAtIndex(currentIndex, ListView.Contain)
    }

    Connections {
        target: control.target
        enabled: !!target

        function onTextEdited() {
            control.refresh()
        }

        function onAccepted() {
            if (popup.opened)
                control.accept(control.currentIndex)
        }
    }

    Shortcut {
        sequence: "Down"
        enabled: !!control.target && control.target.activeFocus && popup.opened
        onActivated: control.moveSelection(1)
    }

    Shortcut {
        sequence: "Up"
        enabled: !!control.target && control.target.activeFocus && popup.opened
        onActivated: control.moveSelection(-1)
    }

    Shortcut {
        sequence: "Tab"
        enabled: !!control.target && control.target.activeFocus && popup.opened
        onActivated: control.accept(control.currentIndex)
    }

    Shortcut {
        sequence: "Escape"
        enabled: !!control.target && control.target.activeFocus && popup.opened
        onActivated: popup.close()
    }

    QQC.Popup {
        id: popup

        parent: control.target
        x: 0
        y: control.target ? control.target.height : 0
        width: control.target ? control.target.width : 0
        height: Math.min(list.contentHeight, control.maximumVisibleItems * Tokens.geometryControlHeightPx)
        padding: Tokens.space4
        modal: false
        focus: false
        closePolicy: QQC.Popup.CloseOnPressOutside

        background: Rectangle {
            radius: Theme.cardRadius
            color: Theme.comboPopupBackground
            border.width: 1
            border.color: Theme.border
        }

        contentItem: ListView {
            id: list

            clip: true
            model: control.suggestions
            currentIndex: control.currentIndex
            boundsBehavior: Flickable.StopAtBounds
            implicitHeight: Math.min(contentHeight,
                                     control.maximumVisibleItems * Tokens.geometryControlHeightPx)

            delegate: Rectangle {
                id: suggestionDelegate
                required property string modelData
                required property int index

                width: list.width
                height: Tokens.geometryControlHeightPx
                radius: Theme.xsRadius
                color: index === control.currentIndex ? Theme.selection
                     : pointer.containsMouse ? Theme.rowHover : "transparent"

                Text {
                    renderType: Text.NativeRendering
                    anchors.fill: parent
                    anchors.leftMargin: Theme.space8
                    anchors.rightMargin: Theme.space8
                    verticalAlignment: Text.AlignVCenter
                    elide: Text.ElideMiddle
                    text: suggestionDelegate.modelData
                    color: Theme.text
                    font.family: Theme.monoFontFamily
                    font.pixelSize: Theme.fontSize
                    font.weight: Theme.fontWeight
                }

                MouseArea {
                    id: pointer

                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onEntered: {
                        control.currentIndex = suggestionDelegate.index
                        list.currentIndex = suggestionDelegate.index
                    }
                    onClicked: control.accept(suggestionDelegate.index)
                }

                Accessible.role: Accessible.ListItem
                Accessible.name: suggestionDelegate.modelData
                Accessible.selected: suggestionDelegate.index === control.currentIndex
            }
        }
    }
}
