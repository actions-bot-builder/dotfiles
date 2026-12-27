pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls as QQC

// Completes delimited template variables in a TextField. Ctrl+Space opens the
// popup on demand; typing an opening delimiter opens it automatically.
Item {
    id: control

    property var target: null
    property var variables: []
    property string prefixDelimiter: "{"
    property string suffixDelimiter: "}"
    property int maximumVisibleItems: 7
    property int manualMaximumVisibleItems: 3
    property var suggestions: []
    property int currentIndex: -1
    property int visibleItemLimit: maximumVisibleItems

    readonly property bool popupVisible: popup.opened
    readonly property int completionCount: suggestions.length
    readonly property var variableNames: normalizedVariables().map((entry) => entry.name)

    signal activated(string value)

    onTargetChanged: Qt.callLater(refresh)
    onVariablesChanged: if (popup.opened) refresh()
    onEnabledChanged: if (!enabled) popup.close()

    function cleanName(raw) {
        let value = String(raw === undefined || raw === null ? "" : raw).trim()
        if (prefixDelimiter.length > 0 && value.startsWith(prefixDelimiter))
            value = value.slice(prefixDelimiter.length)
        if (suffixDelimiter.length > 0 && value.endsWith(suffixDelimiter))
            value = value.slice(0, -suffixDelimiter.length)
        return value.trim()
    }

    function normalizedVariables() {
        const result = []
        const entries = Array.from(variables || [])
        for (let i = 0; i < entries.length; ++i) {
            const entry = entries[i]
            const name = cleanName(entry && typeof entry === "object" && entry.name !== undefined
                                    ? entry.name : entry)
            if (name.length === 0)
                continue
            result.push({
                name: name,
                token: prefixDelimiter + name + suffixDelimiter,
                description: entry && typeof entry === "object" ? String(entry.description || "") : ""
            })
        }
        return result
    }

    function isVariableCharacter(character) {
        return character === "_" || /^[A-Za-z0-9]$/.test(character)
                || character.toLocaleLowerCase() !== character.toLocaleUpperCase()
    }

    function currentTokenRange() {
        if (!target || prefixDelimiter.length === 0)
            return { start: target ? target.cursorPosition : 0,
                     end: target ? target.cursorPosition : 0, prefix: "" }

        const value = String(target.text || "")
        const cursor = Math.max(0, Math.min(value.length, Number(target.cursorPosition)))
        const prefixStart = value.lastIndexOf(prefixDelimiter, cursor - prefixDelimiter.length)
        const suffixStart = suffixDelimiter.length > 0
                ? value.lastIndexOf(suffixDelimiter, cursor - suffixDelimiter.length) : -1

        if (prefixStart >= 0 && prefixStart > suffixStart) {
            const partial = value.slice(prefixStart + prefixDelimiter.length, cursor)
            let valid = true
            for (let i = 0; i < partial.length; ++i) {
                if (!isVariableCharacter(partial[i])) {
                    valid = false
                    break
                }
            }
            if (valid) {
                let end = cursor
                while (end < value.length && isVariableCharacter(value[end]))
                    ++end
                if (suffixDelimiter.length > 0 && value.startsWith(suffixDelimiter, end))
                    end += suffixDelimiter.length
                return { start: prefixStart, end: end, prefix: partial }
            }
        }

        return { start: cursor, end: cursor, prefix: "" }
    }

    function matchingVariables(prefix) {
        const query = String(prefix || "").toLocaleLowerCase()
        const all = normalizedVariables()
        const matches = []
        for (let i = 0; i < all.length; ++i) {
            if (all[i].name.toLocaleLowerCase().indexOf(query) >= 0)
                matches.push(all[i])
        }
        return matches
    }

    function refresh() {
        if (!enabled || !target) {
            suggestions = []
            currentIndex = -1
            popup.close()
            return
        }

        const range = currentTokenRange()
        suggestions = matchingVariables(range.prefix)
        currentIndex = suggestions.length > 0 ? 0 : -1
        list.currentIndex = currentIndex
        if (suggestions.length > 0)
            popup.open()
        else
            popup.close()
    }

    function showCompletions() {
        visibleItemLimit = maximumVisibleItems
        refresh()
    }

    function showManualCompletions() {
        visibleItemLimit = manualMaximumVisibleItems
        refresh()
    }

    function moveSelection(delta) {
        if (suggestions.length === 0)
            return
        currentIndex = (currentIndex + delta + suggestions.length) % suggestions.length
        list.currentIndex = currentIndex
        list.positionViewAtIndex(currentIndex, ListView.Contain)
    }

    function insertCompletion(rawName) {
        if (!target)
            return false
        const name = cleanName(rawName)
        if (name.length === 0)
            return false

        const range = currentTokenRange()
        const value = String(target.text || "")
        const token = prefixDelimiter + name + suffixDelimiter
        target.text = value.slice(0, range.start) + token + value.slice(range.end)
        target.cursorPosition = range.start + token.length
        target.forceActiveFocus()
        return true
    }

    function accept(index) {
        if (index < 0 || index >= suggestions.length)
            return false
        const value = suggestions[index].name
        popup.close()
        if (!insertCompletion(value))
            return false
        activated(value)
        return true
    }

    Connections {
        target: control.target
        enabled: !!control.target

        function onTextEdited() {
            if (popup.opened) {
                control.refresh()
            } else if (control.prefixDelimiter.length > 0
                       && control.target.cursorPosition >= control.prefixDelimiter.length
                       && control.target.text.slice(
                              control.target.cursorPosition - control.prefixDelimiter.length,
                              control.target.cursorPosition) === control.prefixDelimiter) {
                control.showCompletions()
            }
        }

        function onAccepted() {
            if (popup.opened)
                control.accept(control.currentIndex)
        }
    }

    Shortcut {
        sequence: "Ctrl+Space"
        enabled: !!control.target && control.target.activeFocus && control.enabled
        onActivated: control.showManualCompletions()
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
        x: control.target ? control.target.cursorRectangle.x : 0
        y: control.target ? control.target.height : 0
        width: control.target ? Math.max(control.target.width, 260) : 0
        height: Math.min(list.contentHeight,
                         control.visibleItemLimit * Tokens.geometryControlHeightPx)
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
                                     control.visibleItemLimit * Tokens.geometryControlHeightPx)

            delegate: Rectangle {
                id: suggestion
                required property var modelData
                required property int index

                width: list.width
                height: Tokens.geometryControlHeightPx + (modelData.description.length > 0 ? Theme.space16 : 0)
                radius: Theme.xsRadius
                color: index === control.currentIndex ? Theme.selection
                     : pointer.containsMouse ? Theme.rowHover : "transparent"

                Column {
                    anchors.fill: parent
                    anchors.leftMargin: Theme.space8
                    anchors.rightMargin: Theme.space8
                    anchors.topMargin: suggestion.modelData.description.length > 0 ? Theme.space2 : 0
                    anchors.bottomMargin: suggestion.modelData.description.length > 0 ? Theme.space2 : 0
                    spacing: Theme.space2

                    Text {
                        renderType: Text.NativeRendering
                        width: parent.width
                        text: suggestion.modelData.token
                        color: Theme.text
                        font.family: Theme.monoFontFamily
                        font.pixelSize: Theme.fontSize
                        font.weight: Theme.fontWeight
                        verticalAlignment: Text.AlignVCenter
                        elide: Text.ElideRight
                    }

                    Text {
                        renderType: Text.NativeRendering
                        width: parent.width
                        visible: suggestion.modelData.description.length > 0
                        text: suggestion.modelData.description
                        color: Theme.muted
                        font.family: Theme.fontFamily
                        font.pixelSize: Theme.xsFontSize
                        elide: Text.ElideRight
                    }
                }

                MouseArea {
                    id: pointer

                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onEntered: {
                        control.currentIndex = suggestion.index
                        list.currentIndex = suggestion.index
                    }
                    onClicked: control.accept(suggestion.index)
                }

                Accessible.role: Accessible.ListItem
                Accessible.name: suggestion.modelData.token
                Accessible.description: suggestion.modelData.description
                Accessible.selected: suggestion.index === control.currentIndex
            }
        }

        onClosed: control.visibleItemLimit = control.maximumVisibleItems
    }
}
