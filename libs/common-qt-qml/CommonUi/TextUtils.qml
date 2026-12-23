import QtQuick
import CommonUi.Helpers 1.0 as Helpers

// Text matching, formatting and elision are the CommonQt implementation. Keep
// only JavaScript RegExp construction here for callers that pass regex terms.
QtObject {
    id: control

    function stripHtml(html) { return Helpers.Utilities.stripHtml(String(html || "")) }
    function decodeEntities(text) { return Helpers.Utilities.decodeEntities(String(text || "")) }
    function elideRight(text, font, width) {
        return Helpers.Utilities.elideRight(String(text || ""), font, Math.floor(Number(width)))
    }
    function compactCount(count) { return Helpers.Utilities.compactCount(Number(count) || 0) }
    function formatClockSeconds(seconds) {
        return Helpers.Utilities.formatClockSeconds(Number(seconds) || 0)
    }
    function alphanumericKey(value) { return Helpers.Utilities.alphanumericKey(String(value || "")) }
    function sanitizedWords(value) { return Helpers.Utilities.sanitizedWords(String(value || "")) }
    function startsWithTitleWords(candidate, words) {
        return Helpers.Utilities.startsWithTitleWords(String(candidate || ""), Array.from(words || []))
    }
    function nameMatchesTitle(candidate, title) {
        return Helpers.Utilities.nameMatchesTitle(String(candidate || ""), String(title || ""))
    }
    function findHighlightSpans(text, terms) {
        return Helpers.Utilities.findHighlightSpans(String(text || ""), Array.from(terms || []))
    }
    function caseFold(value) { return Helpers.Utilities.caseFold(String(value || "")) }
    function isLetterOrNumber(character) {
        return Helpers.Utilities.isLetterOrNumber(String(character || ""))
    }

    function pad2(value) { return String(value).padStart(2, "0") }
    function safeRegex(pattern, flags) {
        try { return new RegExp(String(pattern), String(flags)) }
        catch (error) { return null }
    }
    function addGlobalFlag(flags) {
        const value = String(flags || "")
        return value.indexOf("g") >= 0 ? value : value + "g"
    }
}
