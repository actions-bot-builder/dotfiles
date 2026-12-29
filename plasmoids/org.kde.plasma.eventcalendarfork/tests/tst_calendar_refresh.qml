// The incremental month-day updater is shared with PopupView's calendar parse.
// qmllint disable block-scope-var-declaration missing-property unqualified
import QtQuick
import QtTest

import "../contents/ui/lib/CalendarModelDelta.js" as CalendarDelta

TestCase {
	id: testCase
	name: "CalendarRefresh"

	ListModel {
		id: daysModel
		dynamicRoles: true
	}
	SignalSpy { id: daysDataChanged; target: daysModel; signalName: "dataChanged" }

	function init() {
		daysModel.clear()
		daysModel.append({ isCurrent: true, dayNumber: 1, monthNumber: 1, yearNumber: 2026, showEventBadge: false, events: [] })
		daysModel.append({ isCurrent: true, dayNumber: 2, monthNumber: 1, yearNumber: 2026, showEventBadge: false, events: [] })
		daysModel.append({ isCurrent: true, dayNumber: 3, monthNumber: 1, yearNumber: 2026, showEventBadge: false, events: [] })
		daysDataChanged.clear()
	}

	function eventOnDay(id, dayNumber, hour) {
		return {
			id: id,
			summary: id,
			startDateTime: new Date(2026, 0, dayNumber, hour, 0),
			endDateTime: new Date(2026, 0, dayNumber, hour + 1, 0),
			start: { dateTime: new Date(2026, 0, dayNumber, hour, 0) },
			end: { dateTime: new Date(2026, 0, dayNumber, hour + 1, 0) },
		}
	}

	function applyEvents(events) {
		var buckets = CalendarDelta.buildDayEventBuckets(daysModel, events)
		return CalendarDelta.applyDayUpdates(daysModel, buckets)
	}

	function dayEventCount(index) {
		return CalendarDelta.listValues(daysModel.get(index).events).length
	}

	function test_unchanged_refresh_does_not_touch_month_days() {
		var events = [
			eventOnDay("first", 1, 9),
			eventOnDay("second", 2, 10),
		]
		applyEvents(events)
		compare(dayEventCount(0), 1)
		compare(dayEventCount(1), 1)
		compare(daysModel.get(0).showEventBadge, true)

		daysDataChanged.clear()
		var updates = applyEvents(events)
		compare(updates.length, 0, "an unchanged refresh must not produce day updates")
		compare(daysDataChanged.count, 0, "unchanged days must not be rewritten")
	}

	function test_refresh_only_touches_days_with_added_or_removed_events() {
		var events = [
			eventOnDay("first", 1, 9),
			eventOnDay("second", 2, 10),
		]
		applyEvents(events)
		daysDataChanged.clear()

		var added = events.concat([eventOnDay("third", 2, 11)])
		var updates = applyEvents(added)
		compare(updates.length, 1)
		compare(updates[0].index, 1)
		verify(daysDataChanged.count > 0, "the changed day must be written")
		compare(dayEventCount(1), 2)
		compare(dayEventCount(0), 1)
		compare(dayEventCount(2), 0)

		// Deleting the just-added event only touches its day again.
		daysDataChanged.clear()
		updates = applyEvents(events)
		compare(updates.length, 1)
		compare(updates[0].index, 1)
		verify(daysDataChanged.count > 0, "the day losing its event must be written")
		compare(dayEventCount(1), 1)
		compare(dayEventCount(0), 1)

		// Deleting the event on day 1 leaves day 2 untouched.
		daysDataChanged.clear()
		updates = applyEvents([events[1]])
		compare(updates.length, 1)
		compare(updates[0].index, 0)
		verify(daysDataChanged.count > 0, "the day losing its event must be written")
		compare(dayEventCount(0), 0)
		compare(daysModel.get(0).showEventBadge, false)
		compare(dayEventCount(1), 1)
	}

	function test_multi_day_event_updates_its_days() {
		var multiDay = {
			id: "multi",
			summary: "multi",
			startDateTime: new Date(2026, 0, 1, 20, 0),
			endDateTime: new Date(2026, 0, 3, 8, 0),
			start: { dateTime: new Date(2026, 0, 1, 20, 0) },
			end: { dateTime: new Date(2026, 0, 3, 8, 0) },
		}
		var updates = applyEvents([multiDay])
		compare(updates.length, 3)
		for (var i = 0; i < 3; i++) {
			compare(dayEventCount(i), 1)
			compare(daysModel.get(i).showEventBadge, true)
		}
	}
}
