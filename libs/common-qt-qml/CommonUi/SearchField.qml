pragma ComponentBehavior: Bound

import QtQuick

TextField {
    id: control

    property int debounceMs: 120
    property var grammarPrefixes: []
    property bool syntaxHelpEnabled: false
    property bool searchIconEnabled: false

    readonly property var highlightedPrefixes: {
        const spans = []
        const current = String(text || "")
        let start = 0
        while (start < current.length) {
            while (start < current.length && current[start].trim().length === 0)
                ++start
            const tokenStart = start
            while (start < current.length && current[start].trim().length !== 0)
                ++start
            if (tokenStart === start)
                break
            const token = current.slice(tokenStart, start).toLocaleLowerCase()
            for (let i = 0; i < grammarPrefixes.length; ++i) {
                const prefix = String(grammarPrefixes[i])
                if (prefix.length > 0 && token.startsWith(prefix.toLocaleLowerCase())) {
                    spans.push({ start: tokenStart, length: prefix.length })
                    break
                }
            }
        }
        return spans
    }

    signal searchQueued(string query)
    signal syntaxHelpRequested()

    function highlightedText(span) {
        return text.slice(span.start, span.start + span.length)
    }

    clearButtonEnabled: true
    leadingIconName: searchIconEnabled ? "edit-find" : ""
    trailingIconName: syntaxHelpEnabled ? "help-hint" : ""
    trailingActionAccessibleName: syntaxHelpEnabled ? qsTr("Search syntax and examples") : ""
    placeholderText: qsTr("Search…")
    Accessible.name: qsTr("Search")

    function queueSearchNow(query) {
        debounceTimer.stop()
        searchQueued(query)
    }

    function flushSearch() {
        const pending = debounceTimer.running
        if (pending)
            queueSearchNow(text)
        return pending
    }

    onTextChanged: {
        if (debounceMs > 0)
            debounceTimer.restart()
        else
            searchQueued(text)
    }

    onCleared: queueSearchNow("")
    onTrailingActionTriggered: {
        if (syntaxHelpEnabled)
            syntaxHelpRequested()
    }

    Keys.onEscapePressed: event => {
        if (text.length > 0) {
            text = ""
            queueSearchNow("")
            event.accepted = true
        }
    }

    Timer {
        id: debounceTimer

        interval: Math.max(0, control.debounceMs)
        repeat: false
        onTriggered: control.searchQueued(control.text)
    }

    // SearchBar paints a low contrast wash over matching grammar prefixes.
    // Use the text input's shaped caret positions so the pill follows the
    // rendered glyphs even when font fallback produces fractional advances.
    Repeater {
        model: control.highlightedPrefixes

        Rectangle {
            id: highlight
            objectName: "grammarPrefixHighlight"
            required property var modelData
            property var prefixGeometry: {
                const textLength = control.text.length
                const cursor = control.cursorRectangle
                const cursorPosition = control.positionToRectangle(
                    Math.min(control.cursorPosition, textLength))
                const prefixStart = control.positionToRectangle(
                    Math.min(modelData.start, textLength))
                const prefixEnd = control.positionToRectangle(
                    Math.min(modelData.start + modelData.length, textLength))
                const textOffsetX = cursor.x - cursorPosition.x
                const textOffsetY = cursor.y - cursorPosition.y
                const left = textOffsetX + Math.min(prefixStart.x, prefixEnd.x)
                const right = textOffsetX + Math.max(prefixStart.x, prefixEnd.x)
                return {
                    left: left,
                    right: right,
                    top: textOffsetY + prefixStart.y,
                    height: prefixStart.height
                }
            }

            x: prefixGeometry.left - Tokens.inputSearchPillPadding
            y: Math.round(prefixGeometry.top + (prefixGeometry.height - height) / 2)
            width: prefixGeometry.right - prefixGeometry.left
                   + 2 * Tokens.inputSearchPillPadding
            height: prefixGeometry.height + 2 * Tokens.inputSearchPillPadding
            radius: Tokens.inputSearchPillRadius
            color: Tokens.inputSearchPillFill
            Accessible.ignored: true
        }
    }
}
