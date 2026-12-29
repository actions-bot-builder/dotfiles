// The test delegates expose DayDelegate properties on a plain Item, and the
// Shared JS library is patched to observe external URL opens.
// qmllint disable missing-property unqualified
import QtQuick
import QtTest

import "../contents/ui"
import "../contents/ui/Shared.js" as TestShared

TestCase {
	id: testCase
	name: "DayEventClick"
	when: windowShown
	visible: true
	width: 400
	height: 240

	property Item delegateItem: null
	property Item unsafeDelegateItem: null
	property int dateMatchingPrecision: 3
	property int eventSelections: 0
	property int dayClicks: 0
	property int dayDoubleClicks: 0
	property var openedUrls: []

	Item {
		id: root
		property var today: new Date(2026, 11, 15)
		property var currentDate: new Date(2026, 11, 15)
		property var date: null
		property bool showTooltips: true
		property int borderWidth: 1
	}
	QtObject {
		id: stack
		property int depth: 1
	}
	QtObject {
		id: plasmoid
		property var configuration: ({ monthCellRadius: 0 })
	}

	ListModel {
		id: unsafeDays
		dynamicRoles: true
		Component.onCompleted: append({
			dayNumber: 16,
			monthNumber: 12,
			yearNumber: 2026,
			label: "16",
			isCurrent: true,
			events: [
				{
					summary: "Unsafe link",
					backgroundColor: "#ea4335",
					htmlLink: "javascript:alert(1)",
					start: { dateTime: new Date(2026, 11, 16, 10, 0) },
					end: { dateTime: new Date(2026, 11, 16, 11, 0) },
					startDateTime: new Date(2026, 11, 16, 10, 0),
					endDateTime: new Date(2026, 11, 16, 11, 0),
				},
			],
		})
	}

	ListModel {
		id: days
		dynamicRoles: true
		Component.onCompleted: append({
			dayNumber: 15,
			monthNumber: 12,
			yearNumber: 2026,
			label: "15",
			isCurrent: true,
			events: [
				{
					summary: "Planning",
					backgroundColor: "#1a73e8",
					htmlLink: "https://example.com/event-1",
					start: { dateTime: new Date(2026, 11, 15, 10, 0) },
					end: { dateTime: new Date(2026, 11, 15, 11, 0) },
					startDateTime: new Date(2026, 11, 15, 10, 0),
					endDateTime: new Date(2026, 11, 15, 11, 0),
				},
				{
					summary: "Review",
					backgroundColor: "#0f9d58",
					htmlLink: "https://example.com/event-2",
					start: { dateTime: new Date(2026, 11, 15, 12, 0) },
					end: { dateTime: new Date(2026, 11, 15, 13, 0) },
					startDateTime: new Date(2026, 11, 15, 12, 0),
					endDateTime: new Date(2026, 11, 15, 13, 0),
				},
			],
		})
	}

	Repeater {
		model: days
		DayDelegate {
			id: delegateItem
			width: 120
			height: 120
			Component.onCompleted: testCase.delegateItem = delegateItem
			onClicked: function(mouse) {
				if (mouse === null) {
					testCase.eventSelections++
				} else {
					testCase.dayClicks++
				}
			}
			onDoubleClicked: testCase.dayDoubleClicks++
		}
	}

	Repeater {
		model: unsafeDays
		DayDelegate {
			id: unsafeDelegateItem
			x: 130
			width: 120
			height: 120
			Component.onCompleted: testCase.unsafeDelegateItem = unsafeDelegateItem
			onClicked: function(mouse) {
				if (mouse === null) {
					testCase.eventSelections++
				} else {
					testCase.dayClicks++
				}
			}
			onDoubleClicked: testCase.dayDoubleClicks++
		}
	}

	function init() {
		testCase.eventSelections = 0
		testCase.dayClicks = 0
		testCase.dayDoubleClicks = 0
		testCase.openedUrls = []
		TestShared.openExternalUrl = function(url) {
			testCase.openedUrls.push(url)
			return true
		}
	}

	function test_event_row_hover_sets_pointing_hand_cursor() {
		verify(delegateItem.visible)
		compare(delegateItem.eventCount, 2)
		verify(delegateItem.canShowText)

		mouseMove(delegateItem, 40, 24)
		compare(delegateItem.hoveredEventIndex, 0, "hovering over the first event must update hoveredEventIndex")

		mouseMove(delegateItem, 40, 37)
		compare(delegateItem.hoveredEventIndex, 1, "hovering over the second event must update hoveredEventIndex")

		mouseMove(delegateItem, 40, 100)
		compare(delegateItem.hoveredEventIndex, -1, "moving off the event rows must clear hoveredEventIndex")
	}

	function test_day_click_selects_the_day() {
		verify(delegateItem.visible)
		mouseClick(delegateItem, 40, 100, Qt.LeftButton)

		compare(testCase.dayClicks, 1)
		compare(testCase.eventSelections, 0)
		compare(testCase.openedUrls.length, 0)
	}

	function test_unsafe_event_link_is_not_opened() {
		verify(unsafeDelegateItem.visible)
		compare(unsafeDelegateItem.eventCount, 1)
		mouseClick(unsafeDelegateItem, 40, 24, Qt.LeftButton)

		compare(testCase.eventSelections, 1, "clicking the event should still select its day")
		compare(testCase.dayClicks, 0)
		compare(testCase.openedUrls.length, 0, "unsafe event URLs must not be opened")
	}

	function test_event_rows_open_their_own_events() {
		verify(delegateItem.visible)
		compare(delegateItem.eventCount, 2)
		verify(delegateItem.canShowText)
		compare(delegateItem.visibleRowsCount, 2)

		// Row 0 and row 1 sit under the day header.
		mouseClick(delegateItem, 40, 24, Qt.LeftButton)
		mouseClick(delegateItem, 40, 37, Qt.LeftButton)
		compare(testCase.eventSelections, 2, "clicking an event should select its day")
		compare(testCase.dayClicks, 0, "clicking an event must not be treated as a day click")
		compare(testCase.openedUrls, [
			"https://example.com/event-1",
			"https://example.com/event-2",
		])
	}

	function test_event_double_click_does_not_open_new_event_page() {
		verify(delegateItem.visible)
		mouseDoubleClickSequence(delegateItem, 40, 24, Qt.LeftButton)

		compare(testCase.dayDoubleClicks, 0,
			"double-clicking an event must not trigger the day's new-event page")
		compare(testCase.openedUrls, ["https://example.com/event-1"],
			"double-clicking an event should open the event once")
		compare(testCase.eventSelections, 1)
	}

	function test_day_double_click_still_opens_new_event_page() {
		verify(delegateItem.visible)
		mouseDoubleClickSequence(delegateItem, 40, 100, Qt.LeftButton)

		compare(testCase.dayDoubleClicks, 1,
			"double-clicking empty day space must keep triggering the new-event page")
		compare(testCase.eventSelections, 0)
		compare(testCase.openedUrls.length, 0)
	}
}
