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

    TextMetrics {
        id: cursorMetrics

        font: control.font
        text: control.text.slice(0, control.cursorPosition)
    }

    // SearchBar paints a low contrast wash over matching grammar prefixes.
    // Metrics follow the field's current font and horizontal scroll offset.
    Repeater {
        model: control.highlightedPrefixes

        Rectangle {
            id: highlight
            required property var modelData
            property string prefixText: control.highlightedText(modelData)
            property string beforeText: control.text.slice(0, modelData.start)

            TextMetrics {
                id: prefixMetrics
                font: control.font
                text: highlight.prefixText
            }

            TextMetrics {
                id: beforeMetrics
                font: control.font
                text: highlight.beforeText
            }

            x: control.cursorRectangle.x + beforeMetrics.width
               - cursorMetrics.width - Tokens.inputSearchPillPadding
            y: Math.round((control.height - height) / 2)
            width: prefixMetrics.width + 2 * Tokens.inputSearchPillPadding
            height: prefixMetrics.height + 2 * Tokens.inputSearchPillPadding
            radius: Tokens.inputSearchPillRadius
            color: Tokens.inputSearchPillFill
            Accessible.ignored: true
        }
    }
}
