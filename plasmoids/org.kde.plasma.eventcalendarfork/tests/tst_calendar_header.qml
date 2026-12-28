// The calendar header buttons take their ids and context from the surrounding
// MonthView/PopupView, so the test supplies those bindings directly.
// qmllint disable block-scope-var-declaration missing-property unqualified
import QtQuick
import QtTest

import "../contents/ui"

TestCase {
	id: testCase
	name: "CalendarHeader"
	when: windowShown
	visible: true
	width: 400
	height: 320

	property int refreshCalls: 0
	property int todayResets: 0

	function i18n(text) { return text }
	function i18nd(context, text) { return text }
	function i18ndc(context, comment, text) { return text }

	QtObject {
		id: root
		property int borderWidth: 1
		property real borderOpacity: 0.25
		property int headingFontLevel: 1
		property bool currentMonthContainsToday: false
		property bool highlightCurrentDayWeek: true
		property var today: new Date(2026, 11, 15)
		property var date: null
		property var currentDate: new Date(2026, 11, 15)
		function resetToToday() { testCase.todayResets++ }
	}
	QtObject {
		id: stack
		property int width: 380
		property int height: 280
		property bool busy: false
	}
	QtObject {
		id: logic
		function update() { testCase.refreshCalls++ }
	}

	DaysCalendar {
		id: calendar
		width: 380
		height: 280
		columns: 7
		rows: 6
		headerModel: []
	}
	SignalSpy { id: previousSpy; target: calendar; signalName: "previous" }
	SignalSpy { id: nextSpy; target: calendar; signalName: "next" }

	function init() {
		refreshCalls = 0
		todayResets = 0
		previousSpy.clear()
		nextSpy.clear()
	}

	function findToolButton(iconName, item, buttons) {
		buttons = buttons || []
		if (!item) {
			return buttons
		}
		if (item.icon && item.icon.name === iconName) {
			buttons.push(item)
		}
		var kids = item.children
		for (var i = 0; i < kids.length; ++i) {
			findToolButton(iconName, kids[i], buttons)
		}
		return buttons
	}

	function buttonWithIcon(iconName) {
		var buttons = findToolButton(iconName, calendar)
		compare(buttons.length, 1, "expected exactly one " + iconName + " button")
		return buttons[0]
	}

	function test_refresh_button_sits_left_of_navigation_buttons() {
		waitForRendering(calendar)

		var refresh = buttonWithIcon("view-refresh")
		var previous = buttonWithIcon("go-previous")
		var today = buttonWithIcon("go-jump-today")
		var next = buttonWithIcon("go-next")

		verify(refresh.parent === previous.parent,
			"refresh must share the calendar header row with the navigation buttons")
		verify(refresh.x < previous.x, "refresh must be left of the previous button")
		verify(previous.x < today.x, "previous must be left of Today")
		verify(today.x < next.x, "Today must be left of next")
		verify(refresh.width > 0 && refresh.height > 0)
		compare(refresh.tooltip, "Refresh Events")
		compare(refresh.Accessible.name, "Refresh Events")
	}

	function test_navigation_buttons_trigger_their_actions() {
		waitForRendering(calendar)

		var previous = buttonWithIcon("go-previous")
		var today = buttonWithIcon("go-jump-today")
		var next = buttonWithIcon("go-next")

		calendar.previousLabel = "Previous Month"
		calendar.nextLabel = "Next Month"
		compare(previous.tooltip, "Previous Month")
		compare(next.tooltip, "Next Month")
		compare(today.tooltip, "Today")
		compare(today.Accessible.description, "Reset calendar to today")

		mouseClick(previous, previous.width / 2, previous.height / 2, Qt.LeftButton)
		compare(previousSpy.count, 1)
		compare(nextSpy.count, 0)
		compare(todayResets, 0)
		compare(refreshCalls, 0)

		mouseClick(today, today.width / 2, today.height / 2, Qt.LeftButton)
		compare(todayResets, 1)
		compare(previousSpy.count, 1)
		compare(nextSpy.count, 0)
		compare(refreshCalls, 0)

		mouseClick(next, next.width / 2, next.height / 2, Qt.LeftButton)
		compare(nextSpy.count, 1)
		compare(previousSpy.count, 1)
		compare(todayResets, 1)
		compare(refreshCalls, 0)
	}

	function test_refresh_button_updates_events() {
		waitForRendering(calendar)

		var refresh = buttonWithIcon("view-refresh")
		mouseClick(refresh, refresh.width / 2, refresh.height / 2, Qt.LeftButton)
		compare(refreshCalls, 1, "clicking refresh must call logic.update()")
		compare(previousSpy.count, 0, "refresh must not navigate to another month")
		compare(nextSpy.count, 0, "refresh must not navigate to another month")
		compare(todayResets, 0, "refresh must not reset the selected date")
	}
}
