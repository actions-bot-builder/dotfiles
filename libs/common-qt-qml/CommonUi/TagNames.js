.pragma library
.import "TextCase.js" as TextCase
.import "Services.js" as Services

function nativeUtilities() {
    try {
        return Services.utilities()
    } catch (error) {
        // Older SDKs can load the JavaScript implementation independently.
        return null
    }
}

// Matches CommonUi::normalizeTags: trim, uppercase, discard empty values and
// keep the first occurrence of each normalized tag.
function normalizeTags(tags) {
    const values = Array.from(tags || [], value => String(value === undefined || value === null ? "" : value))
    const native = nativeUtilities()
    if (native && typeof native.normalizeTags === "function")
        return native.normalizeTags(values)
    const normalized = []
    const seen = new Set()
    for (const tag of values) {
        const value = tag.trim().toUpperCase()
        if (value.length > 0 && !seen.has(value)) {
            seen.add(value)
            normalized.push(value)
        }
    }
    return normalized
}

// Stable case-insensitive ordering, matching QString::compare(..., Qt::CaseInsensitive).
function sortTagList(tags) {
    const values = Array.from(tags || [], value => String(value))
    const native = nativeUtilities()
    if (native && typeof native.sortTagList === "function")
        return native.sortTagList(values)
    return values.map((value, index) => ({
        value: String(value),
        index: index,
        folded: caseFold(String(value))
    })).sort((left, right) => {
        if (left.folded < right.folded)
            return -1
        if (left.folded > right.folded)
            return 1
        return left.index - right.index
    }).map(entry => entry.value)
}

function caseFold(value) {
    return TextCase.caseFold(value)
}
