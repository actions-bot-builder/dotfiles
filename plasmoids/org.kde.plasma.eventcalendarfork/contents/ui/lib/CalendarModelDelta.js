// Incremental model updates for the Event Calendar agenda and month grids.

function listValues(value) {
	if (value === null || typeof value === "undefined" || typeof value === "string") {
		return []
	}
	if (Array.isArray(value)) {
		return value
	}
	if (typeof value.count === "number" && typeof value.get === "function") {
		var modelItems = []
		for (var i = 0; i < value.count; i++) {
			modelItems.push(value.get(i))
		}
		return modelItems
	}
	if (typeof value.length === "number") {
		var arrayLikeItems = []
		for (var j = 0; j < value.length; j++) {
			arrayLikeItems.push(value[j])
		}
		return arrayLikeItems
	}
	return []
}

function isDate(value) {
	return value instanceof Date || Object.prototype.toString.call(value) === "[object Date]"
}

function isListLike(value) {
	if (Array.isArray(value)) {
		return true
	}
	if (!value || typeof value !== "object") {
		return false
	}
	if (typeof value.count === "number" && typeof value.get === "function") {
		return true
	}
	return typeof value.length === "number"
}

function stableSerialize(value) {
	if (value === null) {
		return "null"
	}
	var type = typeof value
	if (type === "undefined" || type === "function") {
		return "undefined"
	}
	if (type === "string" || type === "boolean") {
		return JSON.stringify(value)
	}
	if (type === "number") {
		return isFinite(value) ? String(value) : "null"
	}
	if (type === "bigint") {
		return JSON.stringify(String(value))
	}
	if (isDate(value)) {
		var time = value.getTime()
		return isFinite(time) ? JSON.stringify(value.toISOString()) : "null"
	}
	if (isListLike(value)) {
		var list = listValues(value)
		var listParts = []
		for (var i = 0; i < list.length; i++) {
			listParts.push(stableSerialize(list[i]))
		}
		return "[" + listParts.join(",") + "]"
	}
	if (type === "object") {
		var keys = Object.keys(value).sort()
		var fields = []
		for (var k = 0; k < keys.length; k++) {
			var key = keys[k]
			var field = value[key]
			if (typeof field === "undefined" || typeof field === "function") {
				continue
			}
			fields.push(JSON.stringify(key) + ":" + stableSerialize(field))
		}
		return "{" + fields.join(",") + "}"
	}
	return JSON.stringify(String(value))
}

function eventListsEqual(left, right) {
	return stableSerialize(listValues(left)) === stableSerialize(listValues(right))
}

function validDate(value) {
	if (value === null || typeof value === "undefined") {
		return null
	}
	var date = isDate(value) ? value : new Date(value)
	return isFinite(date.getTime()) ? date : null
}

function localDayParts(value) {
	var date = validDate(value)
	if (!date) {
		return null
	}
	return {
		year: date.getFullYear(),
		month: date.getMonth(),
		day: date.getDate(),
	}
}

function compareDates(left, right) {
	var a = localDayParts(left)
	var b = localDayParts(right)
	if (!a || !b) {
		if (!a && !b) {
			return 0
		}
		return a ? 1 : -1
	}
	if (a.year !== b.year) {
		return a.year < b.year ? -1 : 1
	}
	if (a.month !== b.month) {
		return a.month < b.month ? -1 : 1
	}
	if (a.day !== b.day) {
		return a.day < b.day ? -1 : 1
	}
	return 0
}

function sameAgendaItem(left, right) {
	if (!left || !right) {
		return false
	}
	if (compareDates(left.date, right.date) !== 0) {
		return false
	}
	return eventListsEqual(left.events, right.events)
		&& eventListsEqual(left.tasks, right.tasks)
}

function planAgendaUpdate(existingItems, nextItems) {
	var working = listValues(existingItems).slice(0)
	var desired = listValues(nextItems)
	var operations = []
	var index = 0

	for (var nextIndex = 0; nextIndex < desired.length; nextIndex++) {
		var nextItem = desired[nextIndex]
		while (index < working.length
			&& compareDates(working[index].date, nextItem.date) < 0) {
			operations.push({ type: "remove", index: index })
			working.splice(index, 1)
		}

		if (index < working.length
			&& compareDates(working[index].date, nextItem.date) === 0) {
			if (!sameAgendaItem(working[index], nextItem)) {
				operations.push({ type: "set", index: index, item: nextItem })
				working[index] = nextItem
			}
			index++
		} else {
			operations.push({ type: "insert", index: index, item: nextItem })
			working.splice(index, 0, nextItem)
			index++
		}
	}

	while (index < working.length) {
		operations.push({ type: "remove", index: index })
		working.splice(index, 1)
	}

	return operations
}

function localDayNumber(date) {
	return Math.floor(Date.UTC(date.getFullYear(), date.getMonth(), date.getDate()) / 86400000)
}

function eventDayRange(eventItem, firstDayDate, dayCount) {
	var count = Number(dayCount)
	if (!eventItem || !isFinite(count) || count < 1 || !validDate(firstDayDate)) {
		return null
	}
	count = Math.floor(count)
	var start = validDate(eventItem.startDateTime)
	var end = validDate(eventItem.endDateTime)
	if (!start || !end) {
		return null
	}
	var startNumber = localDayNumber(start)
	var endNumber = localDayNumber(end)
	if (eventItem.end && eventItem.end.date) {
		// All-day events end at midnight of the following day.
		endNumber -= 1
	}
	var firstNumber = localDayNumber(firstDayDate)
	var rawStartIndex = startNumber - firstNumber
	var rawEndIndex = endNumber - firstNumber
	if (rawEndIndex < 0 || rawStartIndex >= count) {
		return null
	}
	var startIndex = Math.max(0, Math.min(count - 1, rawStartIndex))
	var endIndex = Math.max(0, Math.min(count - 1, rawEndIndex))
	if (endIndex < startIndex) {
		return null
	}
	return {
		startIndex: startIndex,
		endIndex: endIndex,
	}
}

function buildDayEventBuckets(days, items) {
	var dayList = listValues(days)
	var buckets = []
	for (var d = 0; d < dayList.length; d++) {
		buckets.push([])
	}
	var eventItems = listValues(items)
	if (!dayList.length || !eventItems.length) {
		return buckets
	}
	var firstDay = dayList[0] || {}
	var firstDayDate = new Date(firstDay.yearNumber, firstDay.monthNumber - 1, firstDay.dayNumber)
	if (!validDate(firstDayDate)) {
		return buckets
	}
	for (var i = 0; i < eventItems.length; i++) {
		var range = eventDayRange(eventItems[i], firstDayDate, dayList.length)
		if (!range) {
			continue
		}
		for (var dayIndex = range.startIndex; dayIndex <= range.endIndex; dayIndex++) {
			buckets[dayIndex].push(eventItems[i])
		}
	}
	return buckets
}

function planDayUpdates(days, dayEvents) {
	var dayList = listValues(days)
	var updates = []
	for (var i = 0; i < dayList.length; i++) {
		var current = dayList[i] || {}
		var events = (dayEvents && dayEvents[i]) || []
		var currentEvents = current.events || []
		var eventsChanged = !eventListsEqual(currentEvents, events)
		var showEventBadge = events.length > 0
		var badgeChanged = !!current.showEventBadge !== showEventBadge
		if (eventsChanged || badgeChanged) {
			updates.push({
				index: i,
				events: events,
				showEventBadge: showEventBadge,
				eventsChanged: eventsChanged,
				badgeChanged: badgeChanged,
			})
		}
	}
	return updates
}

function applyDayUpdates(daysModel, dayEvents) {
	var updates = planDayUpdates(daysModel, dayEvents)
	for (var i = 0; i < updates.length; i++) {
		var update = updates[i]
		if (update.eventsChanged) {
			daysModel.setProperty(update.index, "events", update.events)
		}
		if (update.badgeChanged) {
			daysModel.setProperty(update.index, "showEventBadge", update.showEventBadge)
		}
	}
	return updates
}

if (typeof module !== "undefined") {
	module.exports = {
		applyDayUpdates: applyDayUpdates,
		buildDayEventBuckets: buildDayEventBuckets,
		compareDates: compareDates,
		eventDayRange: eventDayRange,
		eventListsEqual: eventListsEqual,
		listValues: listValues,
		planAgendaUpdate: planAgendaUpdate,
		planDayUpdates: planDayUpdates,
		sameAgendaItem: sameAgendaItem,
		stableSerialize: stableSerialize,
	}
}
