.pragma library
.import "Services.js" as Services

// Qt Quick's public shape is JavaScript Date; parsing and formatting use the
// same UTC-aware CommonQt date helpers as the Widgets applications.
function today() { return dateFromIso(Services.utilities().todayIso()) }
function day(value) { return dateFromIso(Services.utilities().dayIso(String(value || ""))) }
function instant(value) {
    const milliseconds = Services.utilities().instantEpochMilliseconds(String(value || ""))
    return milliseconds === null || milliseconds === undefined
            ? invalidDate() : new Date(Number(milliseconds))
}
function dayMonthYear(value) {
    return Services.utilities().dayMonthYear(String(value === undefined || value === null ? "" : value))
}
function isValid(value) { return value instanceof Date && Number.isFinite(value.getTime()) }
function invalidDate() { return new Date(NaN) }
function dateFromIso(value) {
    const match = /^(\d{4})-(\d{2})-(\d{2})$/.exec(String(value || ""))
    if (!match) return invalidDate()
    const date = new Date(0)
    date.setUTCHours(0, 0, 0, 0)
    date.setUTCFullYear(Number(match[1]), Number(match[2]) - 1, Number(match[3]))
    return date.getUTCFullYear() === Number(match[1])
            && date.getUTCMonth() === Number(match[2]) - 1
            && date.getUTCDate() === Number(match[3]) ? date : invalidDate()
}
