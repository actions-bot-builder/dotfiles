// AgendaModel reads time and configuration from the widget root.
// qmllint disable block-scope-var-declaration missing-property unqualified
import QtQuick
import QtTest

import "../contents/ui"

TestCase {
	id: testCase
	name: "AgendaModel"

	function i18n(text) { return text }
	function i18nc(context, text) { return text }

	QtObject {
		id: plasmoid
		property var configuration: ({
			agendaPlaceOverdueTasksOnToday: false,
			agendaBreakupMultiDayEvents: false,
		})
	}
	QtObject {
		id: mockTimeModel
		property var currentTime: new Date(2026, 11, 15, 12, 0)
	}

	AgendaModel {
		id: agendaModel
		timeModel: mockTimeModel
		currentMonth: new Date(2026, 11, 1)
		showNextNumDays: 14
		showAllDaysInMonth: true
		clipPastEvents: false
		clipPastEventsToday: false
		clipEventsOutsideLimits: true
		clipEventsFromOtherMonths: true
	}

	function init() {
		mockTimeModel.currentTime = new Date(2026, 11, 15, 12, 0)
		plasmoid.configuration = {
			agendaPlaceOverdueTasksOnToday: false,
			agendaBreakupMultiDayEvents: false,
		}
		agendaModel.clear()
		agendaModel.currentMonth = new Date(2026, 11, 1)
		agendaModel.showNextNumDays = 14
		agendaModel.showAllDaysInMonth = true
		agendaModel.clipPastEvents = false
		agendaModel.clipPastEventsToday = false
		agendaModel.clipEventsOutsideLimits = true
		agendaModel.clipEventsFromOtherMonths = true
		agendaModel.visibleDateMin = new Date(2026, 10, 24)
		agendaModel.visibleDateMax = new Date(2027, 0, 7)
	}

	function timedEvent(id, hour) {
		return {
			id: id,
			summary: id,
			start: { dateTime: new Date(2026, 11, 15, hour, 0) },
			end: { dateTime: new Date(2026, 11, 15, hour + 1, 0) },
			startDateTime: new Date(2026, 11, 15, hour, 0),
			endDateTime: new Date(2026, 11, 15, hour + 1, 0),
		}
	}

	function task(id, options) {
		return Object.assign({
			id: id,
			kind: "tasks#task",
			title: id,
			start: { dateTime: new Date(2026, 11, 15, 8, 0) },
			end: { dateTime: new Date(2026, 11, 15, 8, 0) },
			startDateTime: new Date(2026, 11, 15, 8, 0),
			endDateTime: new Date(2026, 11, 15, 8, 0),
		}, options || {})
	}

	function test_getDateRange_uses_month_bounds_and_the_agenda_window() {
		var range = agendaModel.getDateRange(new Date(2026, 11, 1))
		compare(range.min.getTime(), new Date(2026, 10, 24).getTime())
		compare(range.max.getTime(), new Date(2027, 0, 7).getTime())

		// A month that does not contain today must not be extended by the
		// "next 14 days" agenda window.
		range = agendaModel.getDateRange(new Date(2027, 1, 1))
		compare(range.min.getTime(), new Date(2027, 0, 25).getTime())
		compare(range.max.getTime(), new Date(2027, 2, 7).getTime())

		agendaModel.showNextNumDays = 40
		range = agendaModel.getDateRange(new Date(2026, 11, 1))
		compare(range.max.getTime(), new Date(2027, 0, 24).getTime(),
			"a long agenda window must extend past the month grid")
	}

	function test_parse_events_orders_events_before_the_task_tree() {
		agendaModel.showAllDaysInMonth = false
		agendaModel.showNextNumDays = 0

		var items = [
			timedEvent("event-late", 9),
			task("task-child", { parent: "task-parent", position: "0002" }),
			timedEvent("event-early", 7),
			task("task-parent", { position: "0001" }),
			task("task-other", { position: "0003" }),
		]
		agendaModel.parseGCalEvents({ items: items })

		compare(agendaModel.count, 1)
		var day = agendaModel.get(0)
		compare(day.events.count, 2)
		compare(day.events.get(0).id, "event-early")
		compare(day.events.get(1).id, "event-late")
		compare(day.tasks.count, 3)
		compare(day.tasks.get(0).id, "task-parent")
		compare(day.tasks.get(1).id, "task-child")
		compare(day.tasks.get(2).id, "task-other")
	}

	function test_parse_events_fills_the_month_and_clips_other_months() {
		agendaModel.showAllDaysInMonth = true
		agendaModel.showNextNumDays = 0

		agendaModel.parseGCalEvents({
			items: [
				timedEvent("in-month", 10),
				{
					id: "next-month",
					summary: "next-month",
					start: { dateTime: new Date(2027, 0, 15, 10, 0) },
					end: { dateTime: new Date(2027, 0, 15, 11, 0) },
					startDateTime: new Date(2027, 0, 15, 10, 0),
					endDateTime: new Date(2027, 0, 15, 11, 0),
				},
				{
					id: "previous-month",
					summary: "previous-month",
					start: { dateTime: new Date(2026, 10, 15, 10, 0) },
					end: { dateTime: new Date(2026, 10, 15, 11, 0) },
					startDateTime: new Date(2026, 10, 15, 10, 0),
					endDateTime: new Date(2026, 10, 15, 11, 0),
				},
			],
		})

		compare(agendaModel.count, 31)
		compare(agendaModel.get(0).date.getDate(), 1)
		compare(agendaModel.get(0).date.getMonth(), 11)
		compare(agendaModel.get(30).date.getDate(), 31)
		var fifteenth = agendaModel.get(14)
		compare(fifteenth.date.getDate(), 15)
		compare(fifteenth.events.count, 1)
		compare(fifteenth.events.get(0).id, "in-month")
	}

	function test_parse_events_clips_past_days_when_requested() {
		agendaModel.showAllDaysInMonth = true
		agendaModel.showNextNumDays = 0
		agendaModel.clipPastEvents = true
		agendaModel.clipPastEventsToday = false
		agendaModel.parseGCalEvents({ items: [] })
		compare(agendaModel.count, 17, "dates before today must be removed")
		compare(agendaModel.get(0).date.getDate(), 15)

		agendaModel.clear()
		agendaModel.clipPastEventsToday = true
		agendaModel.parseGCalEvents({ items: [] })
		compare(agendaModel.count, 16, "today must also be removed from the past")
		compare(agendaModel.get(0).date.getDate(), 16)
	}
}
