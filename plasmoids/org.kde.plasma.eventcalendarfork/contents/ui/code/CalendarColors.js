.pragma library

// Assign calendar colours from the shared semantic accents. Sorting ids makes
// a calendar keep its colour when the API returns the same list in a new order.
var ROLES = ["accent", "success", "warning", "orange", "teal", "violet", "rose", "info"]

function palette(theme) {
	var colors = []
	for (var i = 0; i < ROLES.length; i++) {
		var color = theme ? theme[ROLES[i]] : undefined
		if (color) {
			colors.push(String(color))
		}
	}
	return colors
}

function colorForSlot(theme, slot) {
	var colors = palette(theme)
	if (colors.length === 0) {
		return ""
	}
	var index = slot % colors.length
	return colors[index < 0 ? index + colors.length : index]
}

function calendarIdsOf(calendars) {
	var ids = []
	var source = calendars || []
	for (var i = 0; i < source.length; i++) {
		var entry = source[i]
		if (entry !== undefined && entry !== null) {
			ids.push(String(entry))
		}
	}
	ids.sort()
	return ids
}

function colorForCalendar(theme, calendarId, calendarIds) {
	var id = calendarId ? String(calendarId) : ""
	var slot = calendarIdsOf(calendarIds).indexOf(id)
	if (slot < 0) {
		slot = 0
		for (var i = 0; i < id.length; i++) {
			slot = (slot * 31 + id.charCodeAt(i)) % 4096
		}
	}
	return colorForSlot(theme, slot)
}
