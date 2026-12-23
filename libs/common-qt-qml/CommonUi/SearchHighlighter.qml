pragma ComponentBehavior: Bound

import QtQuick

// Search highlight state shared by QML list delegates. A literal term is
// `{ text, caseSensitive }`; a regular expression term can use a JavaScript
// RegExp in `regex` or `{ regexPattern, regexFlags }`. `toRichText()` is the
// Qt Quick equivalent of CommonUi::SearchHighlighter::paint(): it escapes all
// source text and wraps matched spans with the same yellow/black highlight.
//
// The default parser and the span search are the module's shared helpers, not
// copies: a query has to be tokenized exactly like the model filters it, and a
// span has to be found exactly like TextUtils/C++ finds it.
QtObject {
    id: control

    property string query: ""
    property var parser: null
    property var attachedEdit: null
    property var attachedView: null
    property color highlightBackground: "#ffeb3b"
    property color highlightTextColor: "#000000"
    property var parsedSet: ({ terms: [], fields: ({}) })
    // TextUtils is a plain QtObject (its TextMetrics child serves elide()), so
    // one instance is owned here and the shared span search is called on it.
    property TextUtils textUtils: TextUtils {}
    property Connections editConnections: Connections {
        target: control.attachedEdit
        enabled: !!control.attachedEdit

        function onTextChanged() {
            if (control.attachedEdit)
                control.setQuery(String(control.attachedEdit.text || ""))
        }
    }

    signal termsChanged()

    onQueryChanged: reparse()
    onParserChanged: reparse()
    onAttachedEditChanged: {
        if (attachedEdit && attachedEdit.text !== undefined)
            setQuery(String(attachedEdit.text || ""))
    }

    Component.onCompleted: parsedSet = normalizeSet(parsedSet)

    function normalizeSet(value) {
        const source = value || ({})
        const fields = ({})
        const sourceFields = source.fields || ({})
        const fieldNames = Object.keys(sourceFields)
        for (let i = 0; i < fieldNames.length; ++i)
            fields[fieldNames[i]] = Array.from(sourceFields[fieldNames[i]] || [])
        const terms = Array.from(source.terms || [])
        return {
            terms: terms,
            fields: fields,
            isEmpty: function() {
                if (terms.length > 0)
                    return false
                const names = Object.keys(fields)
                for (let i = 0; i < names.length; ++i) {
                    if (fields[names[i]].length > 0)
                        return false
                }
                return true
            },
            termsForField: function(field) {
                const name = String(field || "")
                return name.length > 0 && Object.prototype.hasOwnProperty.call(fields, name)
                        ? fields[name] : terms
            }
        }
    }

    function parsePlainQuery(value) {
        // ModelUtils.searchTokens() is what the models filter with, including
        // the native QString::toCaseFolded() contract. Tokenizing again here
        // would paint terms the filter never matched.
        const tokens = ModelUtils.searchTokens(value)
        const result = []
        for (let i = 0; i < tokens.length; ++i)
            result.push({ text: tokens[i], caseSensitive: false })
        return { terms: result, fields: ({}) }
    }

    function reparse() {
        const parsed = typeof parser === "function" ? parser(query) : parsePlainQuery(query)
        parsedSet = normalizeSet(parsed)
        termsChanged()
    }

    function setParser(value) {
        parser = typeof value === "function" ? value : null
    }

    function setQuery(value) {
        const next = String(value || "")
        if (query !== next)
            query = next
    }

    function highlightSet() {
        return parsedSet
    }

    function setHighlightSet(value) {
        parsedSet = normalizeSet(value)
        termsChanged()
    }

    function terms() {
        return parsedSet.terms
    }

    function termsForField(field) {
        return parsedSet.termsForField(field)
    }

    function attach(edit) {
        attachedEdit = edit || null
    }

    function attachView(view) {
        // QML delegates bind to parsedSet/termsChanged, so bindings schedule
        // their own repaint. Keep this reference for API symmetry and clients
        // that want to know which view is associated with the helper.
        attachedView = view || null
    }

    // TextUtils owns the span algorithm and its C++/NativeTextUtils parity;
    // this wrapper only adapts the highlighter's argument shapes to it.
    function findHighlightSpans(text, highlightTerms) {
        const source = String(text === undefined || text === null ? "" : text)
        return textUtils.findHighlightSpans(source, Array.from(highlightTerms || []))
    }

    function matchingTerms(field, text) {
        const matched = []
        const candidates = termsForField(field)
        for (let i = 0; i < candidates.length; ++i) {
            if (findHighlightSpans(text, [candidates[i]]).length > 0)
                matched.push(candidates[i])
        }
        return matched
    }

    function escapeHtml(value) {
        return String(value).replace(/&/g, "&amp;")
                .replace(/</g, "&lt;")
                .replace(/>/g, "&gt;")
                .replace(/\"/g, "&quot;")
                .replace(/'/g, "&#39;")
    }

    function toRichText(text, field) {
        const source = String(text === undefined || text === null ? "" : text)
        const spans = findHighlightSpans(source, termsForField(field))
        if (spans.length === 0)
            return escapeHtml(source)

        const background = escapeHtml(highlightBackground.toString())
        const ink = escapeHtml(highlightTextColor.toString())
        let result = ""
        let cursor = 0
        for (let i = 0; i < spans.length; ++i) {
            const span = spans[i]
            result += escapeHtml(source.slice(cursor, span.start))
            result += '<span style="background-color:' + background + ';color:' + ink + '">'
                    + escapeHtml(source.slice(span.start, span.start + span.length)) + "</span>"
            cursor = span.start + span.length
        }
        result += escapeHtml(source.slice(cursor))
        return result
    }
}
