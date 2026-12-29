.pragma library

// Pure helpers shared by the taskbar and desktop widgets, kept free of Plasma
// imports so a plain qmltestrunner suite can exercise them.

function formatTime(ms) {
    const value = Number(ms)
    if (!isFinite(value) || value <= 0)
        return "0:00"
    const totalSec = Math.floor(value / 1000)
    const min = Math.floor(totalSec / 60)
    const sec = totalSec % 60
    return min + ":" + (sec < 10 ? "0" : "") + sec
}

function quoteSearchValue(value) {
    return String(value || "").trim()
        .replace(/\\/g, "\\\\")
        .replace(/\"/g, "\\\"")
}

function authorSearchQuery(authorName) {
    return "author:\"" + quoteSearchValue(authorName) + "\""
}

function artistNames(artistField) {
    const names = []
    const seen = new Set()
    for (const part of String(artistField || "").split(/[，;]/)) {
        const name = part.trim()
        const key = name.toLocaleLowerCase()
        if (key.length === 0 || seen.has(key))
            continue
        seen.add(key)
        names.push(name)
    }
    return names
}

function searchSuggestions(tracks, maximumPerField) {
    const result = []
    const seen = new Set()
    const limit = Math.max(1, Number(maximumPerField) || 100)
    const fields = [
        ["title:", "t"],
        ["author:", "a"],
        ["artist:", "a"],
        ["album:", "b"],
        ["date:", "dt"],
        ["path:", "p"]
    ]
    const rows = Array.isArray(tracks) ? tracks : []

    for (const [prefix, role] of fields) {
        let count = 0
        for (const row of rows) {
            const rawValue = String((row && row[role]) || "").trim()
            const values = (prefix === "author:" || prefix === "artist:") && rawValue.length > 0
                ? artistNames(rawValue) : [rawValue]
            for (const value of values) {
                const candidate = value.length > 0
                    ? prefix + "\"" + quoteSearchValue(value) + "\""
                    : prefix
                if (seen.has(candidate))
                    continue
                seen.add(candidate)
                result.push(candidate)
                if (++count >= limit)
                    break
            }
            if (count >= limit)
                break
        }
    }
    return result
}

// The app sends one entry per linked artist under "l". Depending on how the
// value travels to QML it is either a real JS Array or a sequence (QVariantList
// on the C++ side), and Array.isArray() is false for the latter even though
// length and indexing work. Accept any array-like, keep only links that can be
// opened, and default the panel's three circles per row.
function artistLinks(track, maximum) {
    const limit = Math.max(1, Number(maximum) || 3)
    const raw = track ? track.l : null
    const result = []
    if (!raw || typeof raw.length !== "number")
        return result

    for (let index = 0; index < raw.length && result.length < limit; ++index) {
        const link = raw[index]
        const url = String((link && link.u) || "")
        if (url.length === 0)
            continue
        result.push({
            n: String((link && link.n) || ""),
            u: url,
            i: String((link && link.i) || "")
        })
    }
    return result
}

function seekTarget(positionMs, durationMs, deltaMs) {
    const duration = Math.max(0, Number(durationMs) || 0)
    const target = (Number(positionMs) || 0) + (Number(deltaMs) || 0)
    return Math.max(0, Math.min(duration, target))
}

function artworkSource(artUrl, active, fallback) {
    const art = String(artUrl || "")
    return active && art.length > 0 ? art : String(fallback || "")
}

function isCurrentTrack(track, playingRow, playingPath) {
    if (!track)
        return false
    if (Number(playingRow) >= 0 && Number(track.r) === Number(playingRow))
        return true
    return String(playingPath || "").length > 0 && String(track.p || "") === String(playingPath)
}

function trackCountLabel(count) {
    const value = Number(count)
    const n = isFinite(value) && value > 0 ? Math.floor(value) : 0
    return n === 1 ? "1 track" : n + " tracks"
}
