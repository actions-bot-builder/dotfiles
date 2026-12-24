// Legacy QML/JS keeps var declarations in block scope; changing to let would alter closure semantics.
// qmllint disable block-scope-var-declaration
import QtQuick
import QtTest

import "../contents/ui/code/CalendarColors.js" as CalendarColors
import CommonUi 1.0 as WidgetTheme

TestCase {
	name: "CalendarColors"

	function test_calendarsGetDistinctTokenAccents() {
		var ids = ["owner@example.invalid", "family@example.invalid", "shared@example.invalid"]
		var colors = ids.map(function(id) {
			return CalendarColors.colorForCalendar(WidgetTheme.Theme, id, ids)
		})

		compare(colors.length, ids.length)
		compare(new Set(colors).size, ids.length)
		for (var i = 0; i < colors.length; i++)
			verify(CalendarColors.palette(WidgetTheme.Theme).indexOf(colors[i]) >= 0)
	}

	function test_calendarColourDoesNotDependOnListOrder() {
		var ids = ["b@example.invalid", "a@example.invalid", "c@example.invalid"]
		compare(
			CalendarColors.colorForCalendar(WidgetTheme.Theme, "b@example.invalid", ids),
			CalendarColors.colorForCalendar(WidgetTheme.Theme, "b@example.invalid", ["c@example.invalid", "b@example.invalid", "a@example.invalid"])
		)
	}

	function test_semanticCalendarAccentsAreDistinct() {
		var colors = CalendarColors.palette(WidgetTheme.Theme)
		compare(colors.length, 8)
		compare(new Set(colors).size, colors.length)
	}

	function test_paletteSlotsWrapAndUnknownCalendarsRemainStable() {
		compare(CalendarColors.colorForSlot(WidgetTheme.Theme, 8),
			CalendarColors.colorForSlot(WidgetTheme.Theme, 0))
		compare(CalendarColors.colorForSlot(WidgetTheme.Theme, -1),
			CalendarColors.colorForSlot(WidgetTheme.Theme, 7))
		compare(CalendarColors.colorForCalendar(WidgetTheme.Theme, "primary", []),
			CalendarColors.colorForCalendar(WidgetTheme.Theme, "primary", []))
	}

	function test_missingThemeReturnsNoColour() {
		compare(CalendarColors.colorForCalendar({}, "a@example.invalid", ["a@example.invalid"]), "")
	}
}
