.pragma library
.import CommonUi.Helpers 1.0 as Helpers

// Qt Quick's public shape is JavaScript Date; parsing and formatting use the
// same UTC-aware CommonQt date helpers as the Widgets applications.
function today() { return dateFromIso(Helpers.Utilities.todayIso()) }
function day(value) { return dateFromIso(Helpers.Utilities.dayIso(String(value || ""))) }
function instant(value) {
    const milliseconds = Helpers.Utilities.instantEpochMilliseconds(String(value || ""))
    return milliseconds === null || milliseconds === undefined
            ? invalidDate() : new Date(Number(milliseconds))
}
function dayMonthYear(value) {
    return Helpers.Utilities.dayMonthYear(String(value === undefined || value === null ? "" : value))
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
