pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls as QQC

Item {
    id: control

    property var target: null
    property var entries: []
    property var suggestions: []
    property int currentIndex: -1
    property int maximumVisibleItems: 8
    property bool manualOpen: false

    readonly property bool completionsVisible: popup.opened

    signal activated(string value)

    onTargetChanged: Qt.callLater(function() { refresh(false) })
    onEntriesChanged: {
        if (manualOpen)
            refresh(false)
    }
    onEnabledChanged: {
        if (!enabled)
            popup.close()
    }

    function matchingEntries(query) {
        const needle = String(query || "").toLocaleLowerCase()
        const seen = new Set()
        const result = []
        const values = Array.from(entries || [])
        for (let i = 0; i < values.length; ++i) {
            const value = String(values[i]).trim()
            const folded = value.toLocaleLowerCase()
            if (value.length === 0 || seen.has(value) || (needle.length > 0 && folded.indexOf(needle) < 0))
                continue
            seen.add(value)
            result.push(value)
        }
        return result
    }

    function refresh(manual) {
        if (!enabled || !target) {
            suggestions = []
            manualOpen = false
            popup.close()
            return
        }

        if (manual) {
            manualOpen = true
        } else if (!manualOpen) {
            suggestions = []
            popup.close()
            return
        }

        const query = String(target.text || "").trim()
        suggestions = matchingEntries(query)
        if (suggestions.length === 0 && manual)
            suggestions = matchingEntries("")
        if (suggestions.length === 0) {
            manualOpen = false
            currentIndex = -1
            popup.close()
            return
        }
        currentIndex = suggestions.length > 0 ? 0 : -1
        list.currentIndex = currentIndex
        popup.open()
    }

    function showCompletions() {
        if (!popup.opened)
            refresh(true)
    }

    function toggleCompletions() {
        if (manualOpen || popup.opened) {
            manualOpen = false
            popup.close()
        } else {
            showCompletions()
        }
    }

    function accept(index) {
        if (!target || index < 0 || index >= suggestions.length)
            return false
        const value = String(suggestions[index])
        target.text = value
        target.cursorPosition = value.length
        target.forceActiveFocus()
        manualOpen = false
        popup.close()
        activated(value)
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
        enabled: !!control.target

        function onTextEdited() {
            control.refresh(false)
        }

        function onAccepted() {
            if (popup.opened)
                control.accept(control.currentIndex)
        }
    }

    Shortcut {
        sequence: "Ctrl+Space"
        enabled: !!control.target && control.target.activeFocus && control.enabled
        onActivated: control.toggleCompletions()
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
        onClosed: control.manualOpen = false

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
                    elide: Text.ElideRight
                    text: suggestionDelegate.modelData
                    color: Theme.text
                    font.family: Theme.fontFamily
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
