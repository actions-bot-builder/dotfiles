// Legacy QML/JS keeps var declarations in block scope; changing to let would alter closure semantics.
// qmllint disable block-scope-var-declaration
import QtQuick

import "Shared.js" as Shared
import "lib/CalendarModelDelta.js" as CalendarDelta

ListModel {
	id: agendaModel
	property var eventModel
	property var timeModel

	dynamicRoles: false

	property bool populating: false
	// onPopulatingChanged: console.log(Date.now(), 'agendaModel.populating', populating)
	property int parseGeneration: 0
	property int parseChunkSize: 50

	property int showNextNumDays: 14
	property bool showAllDaysInMonth: true
	property bool clipPastEvents: false
	property bool clipPastEventsToday: false
	property bool clipEventsOutsideLimits: true
	property bool clipEventsFromOtherMonths: true
	property date visibleDateMin: new Date()
	property date visibleDateMax: new Date()
	property date currentMonth: new Date()

	function getDateRange(targetDate) {
		// console.log('getDateRange')
		// console.log('  target', targetDate)
		var today = new Date(timeModel.currentTime)
		// console.log('   today', today)

		// We could calculate how many days are shown before the start of the month,
		// like monthView.firstDisplayedDate() does, but it's easier to just fetch
		// a constant 7 days and crop the unused events.
		var targetMonthMin = new Date(targetDate.getFullYear(), targetDate.getMonth(), 1)
		var dateMin = new Date(targetMonthMin.getFullYear(), targetMonthMin.getMonth(), targetMonthMin.getDate() - 7)

		// Same as dateMin, we just add 7 days after the end of the month,
		// instead of using monthView.lastDisplayedDate(), as it's easier.
		// targetMonthMaxExclusive is the first day of the next month,
		// so we only need to add 6 days.
		var targetMonthMaxExclusive = new Date(targetDate.getFullYear(), targetDate.getMonth()+1, 1)
		var monthViewDateMax = new Date(targetMonthMaxExclusive.getFullYear(), targetMonthMaxExclusive.getMonth(), targetMonthMaxExclusive.getDate() + 6)

		// If the targetDate is from today's month, then we need to check if
		// agendaViewDateMax is later than monthViewDateMax.
		var targetMonthContainsToday = targetMonthMin <= today && today < targetMonthMaxExclusive
		var dateMax
		if (targetMonthContainsToday) {
			var agendaViewDateMax = new Date(today.getFullYear(), today.getMonth(), today.getDate() + agendaModel.showNextNumDays)
			dateMax = new Date(Math.max(monthViewDateMax, agendaViewDateMax))
		} else {
			dateMax = monthViewDateMax
		}

		// console.log('     min', dateMin)
		// console.log('     max', dateMax)
		return {
			min: dateMin,
			max: dateMax,
		}
	}

	function buildAgendaItem(dateTime) {
		return {
			date: new Date(dateTime),
			events: [],
			tasks: [],
		};
	}

	function addAgendaItemIfMissing(agendaItemList, day) {
		// console.log(day);

		// Check if an agendaItem with this date already exists.
		var index = -1
		for (var i = 0; i < agendaItemList.length; i++) {
			var agendaItem = agendaItemList[i]
			if (Shared.isSameDate(day, agendaItem.date)) {
				index = i
				break
			}
		}
		if (index >= 0) {
			// It does, so skip.
			return
		}

		// It doesn't, so we need to insert an item.
		var newAgendaItem = buildAgendaItem(day)

		// Insert before the agendaItem with a higher date.
		for (var i = 0; i < agendaItemList.length; i++) {
			var agendaItem = agendaItemList[i]
			if (Shared.isDateEarlier(day, agendaItem.date)) {
				index = i
				break
			}
		}

		if (index >= 0) {
			// Insert at index
			agendaItemList.splice(i, 0, newAgendaItem)
		} else {
			// Append
			agendaItemList.push(newAgendaItem)
		}
		// console.log('uneventfulDay:', day)
	}

	function getAgendaItemByDate(agendaItemList, date) {
		for (var i = 0; i < agendaItemList.length; i++) {
			var agendaItem = agendaItemList[i]
			if (Shared.isSameDate(agendaItem.date, date)) {
				return agendaItem
			}
		}
		return null
	}
	function insertEventAtDate(agendaItemList, date, eventItem) {
		var agendaItem = getAgendaItemByDate(agendaItemList, date);
		if (!agendaItem) {
			agendaItem = buildAgendaItem(date)
			agendaItemList.push(agendaItem)
		}
		if (eventItem.kind === 'tasks#task') {
			agendaItem.tasks.push(eventItem)
		} else {
			agendaItem.events.push(eventItem)
		}
	}

	function sortSubTasks(eventList) {
		var orderedItems = []
		var orderedTasks = []
		var taskById = {}
		var childrenByParent = {}
		var visitedTasks = {}
		function taskVisitKey(taskItem) {
			if (taskItem && taskItem.id) {
				return taskItem.id
			}
			return [
				taskItem && taskItem.parent || "",
				taskItem && taskItem.position || "",
				taskItem && taskItem.title || "",
			].join("|")
		}

		for (var i = 0; i < eventList.length; i++) {
			var eventItem = eventList[i]
			if (eventItem.kind === 'tasks#task') {
				orderedTasks.push(eventItem)
				if (eventItem.id) {
					taskById[eventItem.id] = eventItem
				}
			} else {
				orderedItems.push(eventItem)
			}
		}

		for (var j = 0; j < orderedTasks.length; j++) {
			var taskItem = orderedTasks[j]
			var parentId = taskItem.parent || ""
			if (!childrenByParent[parentId]) {
				childrenByParent[parentId] = []
			}
			childrenByParent[parentId].push(taskItem)
		}

		function appendTask(taskItem) {
			var visitKey = taskVisitKey(taskItem)
			if (!taskItem || visitedTasks[visitKey]) {
				return
			}
			visitedTasks[visitKey] = true
			orderedItems.push(taskItem)

			var children = childrenByParent[taskItem.id] || []
			for (var childIndex = 0; childIndex < children.length; childIndex++) {
				appendTask(children[childIndex])
			}
		}

		for (var k = 0; k < orderedTasks.length; k++) {
			var topLevelTask = orderedTasks[k]
			if (!topLevelTask.parent || !taskById[topLevelTask.parent]) {
				appendTask(topLevelTask)
			}
		}

		for (var remainingIndex = 0; remainingIndex < orderedTasks.length; remainingIndex++) {
			appendTask(orderedTasks[remainingIndex])
		}

		eventList.splice(0, eventList.length)
		for (var orderedIndex = 0; orderedIndex < orderedItems.length; orderedIndex++) {
			eventList.push(orderedItems[orderedIndex])
		}
	}

	function parseGCalEvents(data, onComplete) {
		if (!(data && data.items)) {
			if (typeof onComplete === "function") {
				onComplete()
			}
			return
		}
		var generation = ++agendaModel.parseGeneration
		var items = data.items

		if (plasmoid.configuration.agendaPlaceOverdueTasksOnToday) {
			for (var i = 0; i < items.length; i++) {
				var eventItem = items[i]
				if (eventItem.kind == 'tasks#task'
					&& eventItem.due
					&& !eventItem.isCompleted
				) {
					var now = new Date(timeModel.currentTime)
					var taskIsOverdue = eventItem.dueEndTime < now
					if (taskIsOverdue) {
						eventItem.start = {
							date: Shared.localeDateString(now),
						}
						eventItem.end = {
							date: Shared.localeDateString(now),
						}
						eventItem.startDateTime = now
						eventItem.endDateTime = now
					}
				}
			}
		}

		// Sort by start time if event, or position if tasks
		items.sort(function(a,b) {
			var aIsTask = a.kind === 'tasks#task'
			var bIsTask = b.kind === 'tasks#task'
			if (!aIsTask && bIsTask) {
				return -1
			} else if (aIsTask && !bIsTask) {
				return 1
			} else if (aIsTask && bIsTask) {
				var ap = a.position
				var bp = b.position
				if (ap === bp) {
					return 0
				} else if (ap < bp) {
					return -1
				} else { // ap > bp
					return 1
				}
			} else { // neither is task
				return a.startDateTime - b.startDateTime
			}
		})
		sortSubTasks(items)


		var agendaItemList = []
		var itemIndex = 0

		function finalizeAgendaItems() {
			if (generation !== agendaModel.parseGeneration) {
				return
			}

			var today = new Date(timeModel.currentTime)
			var nextNumDaysEndExclusive = new Date(today.getFullYear(), today.getMonth(), today.getDate() + showNextNumDays + 1)
			var currentMonthMin = new Date(currentMonth.getFullYear(), currentMonth.getMonth(), 1)
			var currentMonthMaxExclusive = new Date(currentMonth.getFullYear(), currentMonth.getMonth()+1, 1)
			var currentMonthContainsToday = currentMonthMin <= today && today < currentMonthMaxExclusive

			if (clipEventsFromOtherMonths) {
				// Remove calendar from different months
				for (var i = 0; i < agendaItemList.length; i++) {
					var agendaItem = agendaItemList[i]
					if (agendaItem.date < currentMonthMin || currentMonthMaxExclusive <= agendaItem.date && nextNumDaysEndExclusive < agendaItem.date) {
						// console.log('removed agendaItem:', agendaItem.date)
						agendaItemList.splice(i, 1)
						i--
					}
				}
			}

			if (showAllDaysInMonth) {
				for (var day = new Date(currentMonthMin); day < currentMonthMaxExclusive; day.setDate(day.getDate() + 1)) {
					addAgendaItemIfMissing(agendaItemList, day)
				}
			}

			if (currentMonthContainsToday && showNextNumDays > 0) {
				var todayMidnight = new Date(today.getFullYear(), today.getMonth(), today.getDate())
				for (var day = todayMidnight; day < nextNumDaysEndExclusive; day.setDate(day.getDate() + 1)) {
					addAgendaItemIfMissing(agendaItemList, day)
				}
			}

			if (clipPastEvents) {
				// Remove calendar events before today.
				var minDate = today
				if (!clipPastEventsToday) {
					minDate = new Date(today.getFullYear(), today.getMonth(), today.getDate())
				}
				for (var i = 0; i < agendaItemList.length; i++) {
					var agendaItem = agendaItemList[i]
					if (agendaItem.date < minDate) {
						// console.log('removed agendaItem:', agendaItem.date)
						agendaItemList.splice(i, 1)
						i--
					}
				}
			}

			// Make sure the agendaItemList is sorted.
			// When we have a in-progress multiday event on the current date,
			// and agendaBreakupMultiDayEvents is false, the current date agendaItem is
			// out of order since the agendaItem is inserted earlier.
			agendaItemList.sort(function(a,b) { return a.date - b.date })


			var existingItems = []
			for (var existingIndex = 0; existingIndex < agendaModel.count; existingIndex++) {
				existingItems.push(agendaModel.get(existingIndex))
			}
			var operations = CalendarDelta.planAgendaUpdate(existingItems, agendaItemList)
			// An unchanged refresh must not rewrite every row: replacing ListModel
			// rows recreates all agenda delegates and makes the popup flash.
			if (operations.length > 0) {
				agendaModel.populating = true
				try {
					for (var operationIndex = 0; operationIndex < operations.length; operationIndex++) {
						var operation = operations[operationIndex]
						if (operation.type === 'set') {
							agendaModel.set(operation.index, operation.item)
						} else if (operation.type === 'insert') {
							if (operation.index >= agendaModel.count) {
								agendaModel.append(operation.item)
							} else {
								agendaModel.insert(operation.index, operation.item)
							}
						} else if (operation.type === 'remove') {
							agendaModel.remove(operation.index, 1)
						}
					}
				} finally {
					agendaModel.populating = false
				}
			}
			if (typeof onComplete === "function") {
				onComplete()
			}
		}

		function processChunk() {
			if (generation !== agendaModel.parseGeneration) {
				return
			}
			var end = Math.min(itemIndex + agendaModel.parseChunkSize, items.length)
			for (; itemIndex < end; itemIndex++) {
				var eventItem = items[itemIndex]
				if (plasmoid.configuration.agendaBreakupMultiDayEvents) {
					// for Max(start, visibleMin) .. Min(end, visibleMax)
					var lowerLimitDate = (agendaModel.clipEventsOutsideLimits && eventItem.startDateTime < agendaModel.visibleDateMin
						? agendaModel.visibleDateMin
						: eventItem.startDateTime
					)
					var upperLimitDate = eventItem.endDateTime
					if (eventItem.end.date) {
						// All Day event "ends" day before.
						upperLimitDate = new Date(eventItem.endDateTime)
						upperLimitDate.setDate(upperLimitDate.getDate() - 1)
					}
					if (agendaModel.clipEventsOutsideLimits && upperLimitDate > agendaModel.visibleDateMax) {
						upperLimitDate = agendaModel.visibleDateMax
					}
					for (var eventItemDate = new Date(lowerLimitDate); eventItemDate <= upperLimitDate; eventItemDate.setDate(eventItemDate.getDate() + 1)) {
						insertEventAtDate(agendaItemList, eventItemDate, eventItem)
					}
				} else {
					var now = new Date(timeModel.currentTime)
					var inProgress = eventItem.startDateTime <= now && now <= eventItem.endDateTime
					if (inProgress) {
						var today = new Date(now.getFullYear(), now.getMonth(), now.getDate())
						insertEventAtDate(agendaItemList, today, eventItem)
					} else {
						insertEventAtDate(agendaItemList, eventItem.startDateTime, eventItem)
					}
				}
			}

			if (itemIndex < items.length) {
				Qt.callLater(processChunk)
				return
			}

			finalizeAgendaItems()
		}

		processChunk()
	}

	Component.onCompleted: {
		parseGCalEvents({ "items": [] })
	}
}
