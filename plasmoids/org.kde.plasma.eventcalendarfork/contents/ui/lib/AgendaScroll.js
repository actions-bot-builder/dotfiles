// Scroll-anchor helpers for the agenda list. They keep the visible day and
// the offset inside that day stable while refreshed rows are inserted, removed
// or resized.

function validDate(value) {
	return value instanceof Date && isFinite(value.getTime())
}

function dateKey(date) {
	if (!validDate(date)) {
		return ""
	}
	return date.getFullYear() + "-" + date.getMonth() + "-" + date.getDate()
}

function numberOr(value, fallback) {
	var number = Number(value)
	return isFinite(number) ? number : fallback
}

function normalizedHeights(heights, count) {
	var list = Array.isArray(heights) ? heights : []
	var rows = []
	for (var i = 0; i < count; i++) {
		var height = numberOr(list[i], 0)
		rows.push(height > 0 ? height : 0)
	}
	return rows
}

function captureAnchor(dates, heights, spacing, scrollY) {
	var days = Array.isArray(dates) ? dates : []
	var rows = normalizedHeights(heights, days.length)
	var gap = Math.max(0, numberOr(spacing, 0))
	var y = Math.max(0, numberOr(scrollY, 0))
	if (days.length === 0) {
		return { date: null, offset: 0, y: y }
	}
	var offsetY = 0
	for (var i = 0; i < days.length; i++) {
		var nextOffset = offsetY + rows[i] + gap
		if (i === days.length - 1 || y < nextOffset) {
			return {
				date: validDate(days[i]) ? new Date(days[i].getTime()) : null,
				offset: Math.max(0, y - offsetY),
				y: y
			}
		}
		offsetY = nextOffset
	}
	return { date: null, offset: 0, y: y }
}

function resolveAnchor(anchor, dates, heights, spacing) {
	if (!anchor) {
		return null
	}
	var days = Array.isArray(dates) ? dates : []
	var rows = normalizedHeights(heights, days.length)
	var gap = Math.max(0, numberOr(spacing, 0))
	var fallbackY = Math.max(0, numberOr(anchor.y, 0))
	var key = validDate(anchor.date) ? dateKey(anchor.date) : ""
	if (key.length > 0) {
		var offsetY = 0
		for (var i = 0; i < days.length; i++) {
			if (validDate(days[i]) && dateKey(days[i]) === key) {
				var offset = Math.max(0, numberOr(anchor.offset, 0))
				if (rows[i] > 0) {
					offset = Math.min(offset, rows[i] + gap)
				}
				return offsetY + offset
			}
			offsetY += rows[i] + gap
		}
	}
	return fallbackY
}

if (typeof module !== "undefined") {
	module.exports = {
		captureAnchor: captureAnchor,
		dateKey: dateKey,
		resolveAnchor: resolveAnchor,
	}
}
