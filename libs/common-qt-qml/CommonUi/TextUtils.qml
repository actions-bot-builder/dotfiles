import QtQuick
import Watchers.Native 1.0 as Native
import "TextCase.js" as TextCase

// QML counterpart of the text algorithms in CommonUi::Text. TextMetrics keeps
// font measurement inside Qt Quick so elision uses the active font and Qt's
// grapheme-aware elision rather than an estimate based on character count.
QtObject {
    id: control

    property TextMetrics _metrics: TextMetrics {
        elide: Text.ElideRight
    }

    function stripHtml(html) {
        const source = String(html || "")
        if (source.length === 0)
            return ""
        try {
            const native = Native.NativeTextUtils
            if (native && typeof native.stripHtml === "function")
                return native.stripHtml(source)
        } catch (error) {
            // Keep the Qt Quick parser fallback for hosts with an older plugin.
        }
        if (source.indexOf("<") < 0 && source.indexOf("&") < 0)
            return source.trim()

        let plain = source
        plain = plain.replace(/<!--[\s\S]*?-->/g, "")
        plain = plain.replace(/<(script|style)\b[^>]*>[\s\S]*?<\/\1\s*>/gi, "")
        plain = plain.replace(/<br\s*\/?>/gi, "\n")
        plain = plain.replace(/<\/(?:p|div|li|h[1-6]|tr|blockquote|section|article)\s*>/gi, "\n")
        plain = plain.replace(/<\/(?:td|th)\s*>/gi, "\t")
        plain = plain.replace(/<[^>]*>/g, "")
        return decodeEntities(plain).trim()
    }

    function elideRight(text, font, width) {
        const source = String(text || "")
        const available = Math.floor(Number(width))
        if (source.length === 0 || !Number.isFinite(available) || available <= 0)
            return ""

        _metrics.font = font
        _metrics.text = source
        if (_metrics.advanceWidth <= available)
            return source

        _metrics.text = "…"
        if (_metrics.advanceWidth > available)
            return ""

        _metrics.text = source

        _metrics.elideWidth = available
        const elided = String(_metrics.elidedText || "")
        if (elided.length === 0)
            return ""
        return elided.replace(/[\s\u00a0]+…$/, "…")
    }

    function compactCount(count) {
        const value = Math.max(0, Math.trunc(Number(count) || 0))
        if (value >= 999500)
            return Math.round(value / 1000000) + "M"
        if (value >= 1000)
            return Math.round(value / 1000) + "K"
        return String(value)
    }

    function formatClockSeconds(seconds) {
        const value = Math.trunc(Number(seconds) || 0)
        if (value <= 0)
            return "0:00"
        const hours = Math.floor(value / 3600)
        const minutes = Math.floor((value % 3600) / 60)
        const remaining = value % 60
        return hours > 0 ? hours + ":" + pad2(minutes) + ":" + pad2(remaining)
                         : minutes + ":" + pad2(remaining)
    }

    function alphanumericKey(value) {
        let key = ""
        const folded = caseFold(String(value || ""))
        for (let index = 0; index < folded.length; ++index) {
            const character = folded[index]
            if (isLetterOrNumber(character))
                key += character
        }
        return key
    }

    function sanitizedWords(value) {
        const words = []
        let current = ""
        const source = caseFold(String(value || ""))
        for (let index = 0; index < source.length; ++index) {
            const character = source[index]
            if (isLetterOrNumber(character)) {
                current += character
            } else if (current.length > 0) {
                words.push(current)
                current = ""
            }
        }
        if (current.length > 0)
            words.push(current)
        return words
    }

    function startsWithTitleWords(candidate, titleWords) {
        const candidateWords = sanitizedWords(candidate)
        const wanted = Array.from(titleWords || [])
        if (candidateWords.length < wanted.length)
            return false
        for (let index = 0; index < wanted.length; ++index) {
            if (candidateWords[index] !== wanted[index])
                return false
        }
        return true
    }

    function nameMatchesTitle(candidate, title) {
        const bracketedText = /\[[^\]]*\]/g
        const parenthesizedText = /\(([^()]*)\)/g
        let cleanCandidate = String(candidate || "").replace(bracketedText, "").trim()
        const cleanTitle = String(title || "").replace(bracketedText, "").trim()

        const titleKey = alphanumericKey(cleanTitle)
        const candidateKey = alphanumericKey(cleanCandidate)
        if (titleKey.length === 0 || candidateKey.length === 0)
            return false

        const titleWords = sanitizedWords(cleanTitle)
        if (titleWords.length < 4) {
            const primaryName = cleanCandidate.replace(parenthesizedText, "").trim()
            const primaryWords = sanitizedWords(primaryName)
            if (primaryWords.length > 0 && alphanumericKey(primaryWords[0]) === titleKey)
                return true
            if (startsWithTitleWords(primaryName, titleWords))
                return true
            parenthesizedText.lastIndex = 0
            let alias
            while ((alias = parenthesizedText.exec(cleanCandidate)) !== null) {
                if (startsWithTitleWords(alias[1], titleWords))
                    return true
            }
            return false
        }

        if (candidateKey.indexOf(titleKey) >= 0)
            return true
        if (titleWords.every(word => candidateKey.indexOf(alphanumericKey(word)) >= 0))
            return true

        const titleSeparator = /\s*[:–—]\s*|\s+-\s+/
        if (titleSeparator.test(cleanTitle)) {
            titleSeparator.lastIndex = 0
            const titlePrefix = cleanTitle.split(titleSeparator)[0].trim()
            const prefixKey = alphanumericKey(titlePrefix)
            const prefixWords = sanitizedWords(titlePrefix)
            if (prefixKey.length > 0 && prefixWords.length >= 2) {
                const primaryCandidate = cleanCandidate.replace(parenthesizedText, "").trim()
                const primaryKey = alphanumericKey(primaryCandidate)
                if (primaryKey.startsWith(prefixKey)
                        || startsWithTitleWords(primaryCandidate, prefixWords))
                    return true

                parenthesizedText.lastIndex = 0
                let alias
                while ((alias = parenthesizedText.exec(cleanCandidate)) !== null) {
                    const aliasKey = alphanumericKey(alias[1])
                    if (aliasKey.startsWith(prefixKey)
                            || startsWithTitleWords(alias[1], prefixWords))
                        return true
                }

                if (titleSeparator.test(primaryCandidate)) {
                    titleSeparator.lastIndex = 0
                    const candidatePrefix = primaryCandidate.split(titleSeparator)[0].trim()
                    if (alphanumericKey(candidatePrefix) === prefixKey)
                        return true
                }
            }
        }
        return false
    }

    function findHighlightSpans(text, terms) {
        const source = String(text || "")
        if (source.length === 0 || !terms || terms.length === 0)
            return []

        const spans = []
        for (const termValue of terms) {
            const term = typeof termValue === "string" ? { text: termValue } : (termValue || ({}))
            const regex = term.regex instanceof RegExp ? term.regex
                    : term.regexPattern !== undefined
                      ? safeRegex(term.regexPattern, term.regexFlags || "") : null
            if (regex) {
                const matcher = new RegExp(regex.source, addGlobalFlag(regex.flags))
                let match
                while ((match = matcher.exec(source)) !== null) {
                    if (match[0].length > 0)
                        spans.push({ start: match.index, length: match[0].length })
                    else
                        matcher.lastIndex += 1
                }
                continue
            }

            const value = String(term.text || "").trim()
            if (value.length === 0)
                continue
            const needle = term.caseSensitive ? value : value.toLowerCase()
            let position = 0
            while (position + value.length <= source.length) {
                const candidate = source.slice(position, position + value.length)
                const matches = term.caseSensitive ? candidate === value
                                                   : candidate.toLowerCase() === needle
                if (matches)
                    spans.push({ start: position, length: value.length })
                position += 1
            }
        }

        spans.sort((left, right) => left.start !== right.start
                    ? left.start - right.start : right.length - left.length)
        const merged = []
        for (const span of spans) {
            if (merged.length === 0) {
                merged.push({ start: span.start, length: span.length })
                continue
            }
            const last = merged[merged.length - 1]
            const lastEnd = last.start + last.length
            const spanEnd = span.start + span.length
            if (span.start <= lastEnd) {
                if (spanEnd > lastEnd)
                    last.length = spanEnd - last.start
            } else {
                merged.push({ start: span.start, length: span.length })
            }
        }
        return merged
    }

    function decodeEntities(text) {
        return String(text).replace(/&(#x[0-9a-f]+|#\d+|amp|lt|gt|quot|apos|nbsp|copy|reg|mdash|ndash|hellip|eacute);/gi,
                                   (entity, value) => {
            const lower = value.toLowerCase()
            if (lower === "amp") return "&"
            if (lower === "lt") return "<"
            if (lower === "gt") return ">"
            if (lower === "quot") return "\""
            if (lower === "apos") return "'"
            if (lower === "nbsp") return "\u00a0"
            if (lower === "copy") return "\u00a9"
            if (lower === "reg") return "\u00ae"
            if (lower === "mdash") return "\u2014"
            if (lower === "ndash") return "\u2013"
            if (lower === "hellip") return "\u2026"
            if (lower === "eacute") return "\u00e9"
            const code = lower.startsWith("#x") ? parseInt(lower.slice(2), 16)
                                                  : parseInt(lower.slice(1), 10)
            return Number.isFinite(code) && code >= 0 && code <= 0x10ffff
                    ? String.fromCodePoint(code) : entity
        })
    }

    function caseFold(value) {
        return TextCase.caseFold(value)
    }

    function isLetterOrNumber(character) {
        if (letterNumberPattern === null) {
            try {
                letterNumberPattern = new RegExp("^[\\p{L}\\p{N}]$", "u")
            } catch (error) {
                letterNumberPattern = false
            }
        }
        if (letterNumberPattern)
            return letterNumberPattern.test(character)
        if (/[A-Za-z0-9]/.test(character))
            return true
        return character.toUpperCase() !== character.toLowerCase()
    }

    function pad2(value) {
        return String(value).padStart(2, "0")
    }

    function safeRegex(pattern, flags) {
        try {
            return new RegExp(String(pattern), String(flags))
        } catch (error) {
            return null
        }
    }

    function addGlobalFlag(flags) {
        const value = String(flags || "")
        return value.indexOf("g") >= 0 ? value : value + "g"
    }

    property var letterNumberPattern: null
}
