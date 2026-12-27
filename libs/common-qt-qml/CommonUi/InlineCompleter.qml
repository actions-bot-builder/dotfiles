import QtQuick

Item {
    id: control

    property var target: null
    property var completionProvider: null
    property var prefixCandidates: []
    property bool caseSensitive: false
    property string suggestion: "" // Full suggestion for a static provider.
    property string completion: ""
    property string completionSuffix: ""

    signal suggestionAccepted(string text)

    readonly property string ghostText: {
        if (!target || !enabled)
            return ""
        if (target.readOnly || target.echoMode !== TextInput.Normal)
            return ""
        const candidate = completion.length > 0 ? completion : suggestion
        const prefix = String(target.text || "")
        if (target.cursorPosition !== prefix.length)
            return ""
        const matchesPrefix = caseSensitive
            ? candidate.startsWith(prefix)
            : candidate.toLocaleLowerCase().startsWith(prefix.toLocaleLowerCase())
        if (candidate.length <= prefix.length || !matchesPrefix)
            return ""
        return completionSuffix.length > 0 ? completionSuffix : candidate.slice(prefix.length)
    }

    onTargetChanged: Qt.callLater(refresh)
    onPrefixCandidatesChanged: refresh()
    onCaseSensitiveChanged: refresh()
    onCompletionProviderChanged: refresh()
    onEnabledChanged: {
        if (!enabled)
            completion = ""
    }

    function refresh() {
        completion = ""
        completionSuffix = ""
        if (!enabled || !target || target.readOnly || target.echoMode !== TextInput.Normal
                || String(target.text || "").length === 0
                || target.cursorPosition !== String(target.text || "").length)
            return
        const prefix = String(target.text || "")
        let result = null
        if (typeof completionProvider === "function") {
            result = completionProvider(prefix, target.cursorPosition)
        } else if (Array.from(prefixCandidates || []).length > 0) {
            const foldedPrefix = prefix.toLocaleLowerCase()
            const matches = Array.from(prefixCandidates || [], value => String(value))
                .filter(value => value.length > prefix.length
                    && (caseSensitive ? value.startsWith(prefix)
                                      : value.toLocaleLowerCase().startsWith(foldedPrefix)))
                .sort((left, right) => left.length - right.length
                    || left.toLocaleLowerCase().localeCompare(right.toLocaleLowerCase()))
            if (matches.length > 0)
                result = { fullText: matches[0], suffix: matches[0].slice(prefix.length) }
        }
        if (!result)
            return
        if (Array.isArray(result))
            result = result.length > 0 ? result[0] : ""
        if (result && typeof result === "object") {
            completion = String(result.fullText || "")
            completionSuffix = String(result.suffix || "")
        } else {
            completion = String(result || "")
        }
    }

    function commit() {
        if (!target || ghostText.length === 0)
            return false
        target.text = completion.length > 0 ? completion : suggestion
        target.cursorPosition = target.text.length
        target.forceActiveFocus()
        refresh()
        suggestionAccepted(target.text)
        return true
    }

    Connections {
        target: control.target
        enabled: !!control.target

        function onTextEdited() {
            control.refresh()
        }

        function onTextChanged() {
            control.refresh()
        }

        function onCursorPositionChanged() {
            control.refresh()
        }
    }

    Shortcut {
        sequence: "Tab"
        context: Qt.WindowShortcut
        autoRepeat: false
        enabled: !!control.target && control.target.activeFocus && control.ghostText.length > 0
        onActivated: control.commit()
    }

    Shortcut {
        sequence: "Right"
        context: Qt.WindowShortcut
        autoRepeat: false
        enabled: !!control.target && control.target.activeFocus && control.ghostText.length > 0
        onActivated: control.commit()
    }

    Text {
        renderType: Text.NativeRendering
        visible: !!control.target && control.ghostText.length > 0 && control.target.activeFocus
        x: control.target ? control.target.mapToItem(control, control.target.cursorRectangle.x,
                                                      control.target.cursorRectangle.y).x : 0
        y: control.target ? control.target.mapToItem(control, control.target.cursorRectangle.x,
                                                      control.target.cursorRectangle.y).y : 0
        height: control.target ? control.target.cursorRectangle.height : implicitHeight
        text: control.ghostText
        font.family: control.target ? control.target.font.family : Theme.fontFamily
        font.pixelSize: control.target ? control.target.font.pixelSize : Theme.fontSize
        font.weight: control.target ? control.target.font.weight : Theme.fontWeight
        color: Theme.dimText
        opacity: 0.72
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
        Accessible.ignored: true
    }
}
