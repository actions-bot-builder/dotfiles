import QtQuick
import QtTest

TestCase {
    id: testCase
    name: "CalendarWidget"
    property var calendarForTest: null

    SignalSpy {
        id: dateSelectedSpy
        target: testCase.calendarForTest
        signalName: "dateSelected"
    }

    function createCalendar(properties) {
        const component = Qt.createComponent(Qt.resolvedUrl("../CommonUi/CalendarWidget.qml"))
        verify(component.status === Component.Ready, component.errorString())
        const calendar = component.createObject(testCase, properties || {})
        verify(calendar !== null, "CalendarWidget did not instantiate")
        calendarForTest = calendar
        dateSelectedSpy.clear()
        return calendar
    }

    function test_initialDateAndLocalizedHeadings() {
        const calendar = createCalendar({ locale: Qt.locale("fr_FR") })

        compare(calendar.selectedDate.getFullYear(), 2025)
        compare(calendar.selectedDate.getMonth(), 10)
        compare(calendar.selectedDate.getDate(), 19)
        compare(calendar.monthYearText, "novembre 2025")
        verify(calendar.selectedDateText.toLowerCase().includes("novembre"),
               "the selected-date display did not use the requested locale")

        calendar.locale = Qt.locale("C")
        compare(calendar.monthYearText, "November 2025")
        verify(calendar.selectedDateText.toLowerCase().includes("november"),
               "changing the locale did not update the selected-date display")

        calendar.destroy()
        calendarForTest = null
    }

    function test_monthNavigationCrossesYearBoundary() {
        const calendar = createCalendar({ locale: Qt.locale("C") })

        calendar.moveMonth(-1)
        compare(calendar.displayedMonth, 9)
        compare(calendar.displayedYear, 2025)
        calendar.moveMonth(2)
        compare(calendar.displayedMonth, 11)
        compare(calendar.displayedYear, 2025)
        calendar.moveMonth(1)
        compare(calendar.displayedMonth, 0)
        compare(calendar.displayedYear, 2026)
        compare(calendar.monthYearText,
                new Date(2026, 0, 1).toLocaleDateString(Qt.locale("C"), "MMMM yyyy"))

        calendar.destroy()
        calendarForTest = null
    }

    function test_selectingDateUpdatesValuePageDisplayAndSignal() {
        const calendar = createCalendar({ locale: Qt.locale("C") })
        const selected = new Date(2026, 1, 3)

        verify(calendar.selectDate(selected))
        compare(calendar.selectedDate.getFullYear(), 2026)
        compare(calendar.selectedDate.getMonth(), 1)
        compare(calendar.selectedDate.getDate(), 3)
        compare(calendar.displayedMonth, 1)
        compare(calendar.displayedYear, 2026)
        compare(calendar.selectedDateText,
                selected.toLocaleDateString(Qt.locale("C"), "dddd, d MMMM yyyy"))
        compare(dateSelectedSpy.count, 1)
        compare(dateSelectedSpy.signalArguments[0][0].getTime(),
                new Date(2026, 1, 3).getTime())

        calendar.destroy()
        calendarForTest = null
    }

    function test_weekNumberColumnIsOptional() {
        const calendar = createCalendar({ locale: Qt.locale("C"), showWeekNumbers: false })
        const withoutWeekNumbers = calendar.implicitWidth
        compare(calendar.showWeekNumbers, false)

        calendar.showWeekNumbers = true
        compare(calendar.showWeekNumbers, true)
        verify(calendar.implicitWidth > withoutWeekNumbers)

        calendar.destroy()
        calendarForTest = null
    }

    function test_selectedDateSummaryAndGridCanMatchWidgetOptions() {
        const calendar = createCalendar({
            locale: Qt.locale("C"),
            showSelectedDate: false,
            gridVisible: true
        })
        compare(calendar.showSelectedDate, false)
        compare(calendar.gridVisible, true)
        verify(!findChild(calendar, "calendarSelectedDateLabel").visible)
        calendar.destroy()
        calendarForTest = null
    }
}
