.pragma library

// QML/JavaScript counterpart of CommonUi::Dates. Date values are returned as
// JavaScript Date objects with UTC fields for calendar days; invalid values are
// represented by an invalid Date, matching an invalid QDate/QDateTime.

function today() {
    const now = new Date()
    return makeUtcDate(now.getUTCFullYear(), now.getUTCMonth() + 1, now.getUTCDate())
}

function day(value) {
    const text = String(value || "").trim()
    if (text.length === 0)
        return invalidDate()

    // QDate::fromString(Qt::ISODate) also accepts timestamps. If that parse
    // fails, the C++ helper retries the first ten characters as an ISO date.
    const match = /^(\d{4})-(\d{2})-(\d{2})/.exec(text)
    if (!match)
        return invalidDate()
    return makeUtcDate(Number(match[1]), Number(match[2]), Number(match[3]))
}

function instant(value) {
    const text = String(value || "").trim()
    const isoDate = /^(\d{4})-(\d{2})-(\d{2})(?:$|T)/.exec(text)
    if (!isoDate || !isValid(makeUtcDate(Number(isoDate[1]), Number(isoDate[2]),
                                         Number(isoDate[3]))))
        return invalidDate()
    const timestamp = Date.parse(text)
    return Number.isFinite(timestamp) ? new Date(timestamp) : invalidDate()
}

function dayMonthYear(value) {
    const original = String(value === undefined || value === null ? "" : value)
    if (original.trim().length === 0)
        return ""
    const parsed = day(original)
    if (!isValid(parsed))
        return original
    return pad2(parsed.getUTCDate()) + "/" + pad2(parsed.getUTCMonth() + 1)
            + "/" + String(parsed.getUTCFullYear()).padStart(4, "0")
}

function isValid(value) {
    return value instanceof Date && Number.isFinite(value.getTime())
}

function invalidDate() {
    return new Date(NaN)
}

function makeUtcDate(year, month, dayOfMonth) {
    const candidate = new Date(0)
    candidate.setUTCHours(0, 0, 0, 0)
    candidate.setUTCFullYear(year, month - 1, dayOfMonth)
    if (candidate.getUTCFullYear() !== year || candidate.getUTCMonth() !== month - 1
            || candidate.getUTCDate() !== dayOfMonth)
        return invalidDate()
    return candidate
}

function pad2(value) {
    return String(value).padStart(2, "0")
}
