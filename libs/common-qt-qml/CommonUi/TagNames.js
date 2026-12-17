.pragma library
.import "TextCase.js" as TextCase

// Matches CommonUi::normalizeTags: trim, uppercase, discard empty values and
// keep the first occurrence of each normalized tag.
function normalizeTags(tags) {
    const normalized = []
    const seen = new Set()
    for (const tag of tags || []) {
        const value = String(tag === undefined || tag === null ? "" : tag).trim().toUpperCase()
        if (value.length > 0 && !seen.has(value)) {
            seen.add(value)
            normalized.push(value)
        }
    }
    return normalized
}

// Stable case-insensitive ordering, matching QString::compare(..., Qt::CaseInsensitive).
function sortTagList(tags) {
    return Array.from(tags || []).map((value, index) => ({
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
