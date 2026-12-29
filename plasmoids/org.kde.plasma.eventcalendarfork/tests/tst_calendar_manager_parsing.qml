import QtQuick
import QtTest
import "../contents/ui/calendars" as Calendars

// Run: qmltestrunner -input tests/tst_calendar_manager_parsing.qml (Qt 6)
TestCase {
	id: testCase
	name: "CalendarManagerParsing"

	QtObject {
		id: logger
		function debug() {}
		function debugJSON() {}
		function log() {}
		function logJSON() {}
	}
	function i18nc(context, text) { return text }

	Calendars.CalendarManager {
		id: manager
		calendarManagerId: "fixture"
		function parseCalendarEvents(calendarId, data) {
			data.items.forEach(function(event) {
				event.backgroundColor = "#123456"
				event.parsedAfterDefaults = event.startDateTime instanceof Date
			})
		}
	}
	SignalSpy { id: fetched; target: manager; signalName: "calendarFetched" }
	SignalSpy { id: added; target: manager; signalName: "eventAdded" }
	SignalSpy { id: removed; target: manager; signalName: "eventRemoved" }
	SignalSpy { id: cleared; target: manager; signalName: "dataCleared" }
	SignalSpy { id: fetching; target: manager; signalName: "fetchingData" }
	SignalSpy { id: allFetched; target: manager; signalName: "allDataFetched" }

	Calendars.CalendarManager {
		id: syncProvider
		calendarManagerId: "sync-provider"
	}

	Calendars.CalendarManager {
		id: asyncProvider
		calendarManagerId: "async-provider"
		property bool fetchPending: false
		onFetchAllCalendars: {
			if (fetchPending) {
				asyncRequests += 1
			}
		}
	}

	Calendars.CalendarManager {
		id: parentManager
		calendarManagerId: "parent"
		onFetchAllCalendars: {
			syncProvider.fetchAll()
			asyncProvider.fetchAll()
		}
		Connections {
			target: syncProvider
			function onFetchingData() { parentManager.asyncRequests += 1 }
			function onAllDataFetched() { parentManager.asyncRequestsDone += 1 }
		}
		Connections {
			target: asyncProvider
			function onFetchingData() { parentManager.asyncRequests += 1 }
			function onAllDataFetched() { parentManager.asyncRequestsDone += 1 }
		}
	}
	SignalSpy { id: parentFetched; target: parentManager; signalName: "allDataFetched" }

	function init() {
		manager.clear()
		fetched.clear()
		added.clear()
		removed.clear()
		cleared.clear()
		fetching.clear()
		allFetched.clear()
		parentFetched.clear()
		asyncProvider.fetchPending = false
	}

	function timedEvent(id) {
		return {
			id: id,
			summary: "Timed",
			start: { dateTime: "2026-10-28T08:30:00Z" },
			end: { dateTime: "2026-10-28T09:30:00Z" },
		}
	}

	function test_setCalendarData_parses_the_stored_events() {
		var data = {
			items: [
				timedEvent("timed"),
				{ id: "all-day", start: { date: "2026-10-28" }, end: { date: "2026-10-29" } },
			],
		}
		manager.setCalendarData("fixture-calendar", data)

		var stored = manager.eventsByCalendar["fixture-calendar"]
		verify(stored === data, "the manager must keep the caller's object")
		var timed = stored.items[0]
		verify(timed.startDateTime instanceof Date, "startDateTime must be set on the stored event")
		compare(timed.startDateTime.getTime(), Date.UTC(2026, 9, 28, 8, 30))
		compare(timed.endDateTime.getTime(), Date.UTC(2026, 9, 28, 9, 30))
		compare(timed.calendarId, "fixture-calendar")
		compare(timed.calendarManagerId, "fixture")
		compare(timed.backgroundColor, "#123456")
		compare(timed.parsedAfterDefaults, true, "implementations run after the default parsing")

		var allDay = stored.items[1]
		compare(allDay.summary, "(No title)")
		compare(allDay.startDateTime.getTime(), new Date(2026, 9, 28).getTime())
		compare(allDay.endDateTime.getTime(), new Date(2026, 9, 29).getTime())
		compare(fetched.count, 1)
	}

	function test_parseSingleEvent_updates_the_event() {
		var event = timedEvent("created")
		manager.parseSingleEvent("fixture-calendar", event)
		verify(event.startDateTime instanceof Date)
		compare(event.endDateTime.getTime(), Date.UTC(2026, 9, 28, 9, 30))
		compare(event.backgroundColor, "#123456")
	}

	function test_add_get_and_remove_event() {
		manager.setCalendarData("fixture-calendar", { items: [] })
		var event = timedEvent("event-1")
		manager.addEvent("fixture-calendar", event)

		compare(manager.eventsByCalendar["fixture-calendar"].items.length, 1)
		verify(manager.getEvent("fixture-calendar", "event-1") === event)
		compare(added.count, 1)

		manager.removeEvent("fixture-calendar", "event-1")
		compare(manager.eventsByCalendar["fixture-calendar"].items.length, 0)
		compare(manager.getEvent("fixture-calendar", "event-1"), undefined)
		compare(removed.count, 1)

		manager.removeEvent("fixture-calendar", "missing")
		compare(removed.count, 1, "removing a missing event must not emit eventRemoved")
	}

	function test_clear_resets_calendars_and_request_counters() {
		manager.setCalendarData("fixture-calendar", { items: [] })
		manager.asyncRequests = 3
		manager.asyncRequestsDone = 1
		manager.clear()

		compare(Object.keys(manager.eventsByCalendar).length, 0)
		compare(manager.asyncRequests, 0)
		compare(manager.asyncRequestsDone, 0)
		verify(manager.clear !== undefined)
	}

	function test_fetchAll_triggers_lifecycle_signals() {
		var start = new Date(2026, 0, 1)
		var end = new Date(2026, 0, 31)
		manager.fetchAll(start, end)

		compare(manager.dateMin.getTime(), start.getTime())
		compare(manager.dateMax.getTime(), end.getTime())
		compare(fetching.count, 1)
		compare(cleared.count, 1)
		compare(allFetched.count, 1, "base fetchAll must complete when there are no async providers")
	}

	function test_parent_fetch_waits_for_every_provider() {
		asyncProvider.fetchPending = true
		parentManager.fetchAll(new Date(2026, 0, 1), new Date(2026, 0, 31))

		compare(parentFetched.count, 0,
			"a synchronous provider must not complete the parent while later providers are still starting")

		asyncProvider.fetchPending = false
		asyncProvider.asyncRequestsDone += 1
		compare(parentFetched.count, 1, "the parent must complete once every provider finished")
	}

	function test_checkIfDone_waits_for_all_async_requests() {
		allFetched.clear()
		manager.asyncRequests = 2
		manager.asyncRequestsDone = 1
		manager.checkIfDone()
		compare(allFetched.count, 0, "fetch must wait for every async request")

		manager.asyncRequestsDone = 2
		compare(allFetched.count, 1, "completion must emit when async requests finish")
	}
}
