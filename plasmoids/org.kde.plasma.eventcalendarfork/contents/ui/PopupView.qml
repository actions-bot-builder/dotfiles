// Legacy QML/JS keeps var declarations in block scope; changing to let would alter closure semantics.
// qmllint disable block-scope-var-declaration
// Plasma exposes context properties (plasmoid, config, i18n, ...) at runtime; qmllint lints the file standalone.
// qmllint disable unqualified
import QtQuick
import QtQuick.Layouts
import org.kde.kirigami as Kirigami

import "lib"
import "lib/CalendarModelDelta.js" as CalendarDelta
import "Shared.js" as Shared
import CommonUi 1.0 as UI

MouseArea {
	id: popup

	onClicked: focus = true

	Rectangle {
		z: -1
		anchors.fill: parent
		color: plasmoid.configuration.showBackground ? UI.Theme.window : "transparent"
		radius: UI.Theme.cardRadius
		border.width: UI.Theme.borderWidth
		border.color: UI.Theme.border
	}

	property int padding: Kirigami.Units.largeSpacing // Assigned in main.qml
	property int topPadding: padding
	property int spacing: 10

	property real screenWidth: Screen.width > 0 ? Screen.width : plasmoid.screenGeometry.width
	property real screenHeight: Screen.height > 0 ? Screen.height : plasmoid.screenGeometry.height
	property real widthScale: Math.max(1, screenWidth / 1920)
	property real heightScale: Math.max(1, screenHeight / 1080)

	property int bottomRowHeight: Math.round(plasmoid.configuration.bottomRowHeight * heightScale)
	property int singleColumnMonthViewHeight: Math.round(plasmoid.configuration.monthHeightSingleColumn * heightScale)

	property int leftColumnWidth: Math.round(plasmoid.configuration.leftColumnWidth * widthScale)
	property int rightColumnWidth: Math.round(plasmoid.configuration.rightColumnWidth * widthScale)

	property int singleColumnWidth: {
		if (showAgenda && showCalendar) {
			return Math.max(leftColumnWidth, rightColumnWidth)
		} else if (showAgenda) {
			return leftColumnWidth
		} else if (showCalendar) {
			return rightColumnWidth
		}
		return 0
	}

	property int singleColumnHeight: {
		var rows = []
		if (showCalendar) {
			rows.push(singleColumnMonthViewHeight)
		}
		if (showAgenda) {
			rows.push(bottomRowHeight)
		}
		var h = 0
		for (var i = 0; i < rows.length; i++) {
			h += rows[i]
		}
		if (rows.length > 1) {
			h += spacing * (rows.length - 1)
		}
		return h
	}

	property bool singleColumn: !twoColumns
	property bool singleColumnFullHeight: !plasmoid.configuration.twoColumns && showAgenda && showCalendar
	property bool twoColumns: plasmoid.configuration.twoColumns && showAgenda && showCalendar

	Layout.minimumWidth: {
		if (twoColumns) {
			return Kirigami.Units.gridUnit * 28
		} else {
			return Kirigami.Units.gridUnit * 14
		}
	}
	Layout.preferredWidth: {
		if (twoColumns) {
			return (leftColumnWidth + spacing + rightColumnWidth) + padding * 2
		} else if (!showAgenda && showCalendar) {
			return 378 * widthScale + padding * 2
		} else {
			return singleColumnWidth + padding * 2
		}
	}

	Layout.minimumHeight: Kirigami.Units.gridUnit * 14
	Layout.preferredHeight: {
		if (singleColumnFullHeight) {
			return plasmoid.screenGeometry.height
		} else if (!showAgenda && showCalendar) {
			return 378 * heightScale + padding + topPadding
		} else if (singleColumn) {
			return singleColumnHeight + padding + topPadding
		} else {
			return bottomRowHeight + padding + topPadding
		}
	}

	property var eventModel
	property var agendaModel

	property bool showAgenda: plasmoid.configuration.widgetShowAgenda
	property bool showCalendar: plasmoid.configuration.widgetShowCalendar
	property bool agendaScrollOnSelect: true
	property bool agendaScrollOnMonthChange: false
	property bool pendingSelectionScroll: false
	property int refreshToken: 0

	property alias today: monthView.today
	property alias selectedDate: monthView.currentDate
	property alias monthViewDate: monthView.displayedDate

	Connections {
		target: monthView
		function onDateSelected(date) {
			// logger.debug('onDateSelected', selectedDate)
			scrollToSelection()
		}
	}
	function scrollToSelection() {
		pendingSelectionScroll = false
		// Any explicit selection supersedes a pending refresh restore.
		refreshToken += 1
		if (!agendaScrollOnSelect) {
			return
		}
		agendaView.scrollToDate(selectedDate)
	}

	onMonthViewDateChanged: {
		logger.debug('onMonthViewDateChanged', monthViewDate)
		var startOfMonth = new Date(monthViewDate)
		startOfMonth.setDate(1)
		agendaModel.currentMonth = new Date(startOfMonth)
		if (agendaScrollOnMonthChange) {
			selectedDate = startOfMonth
			pendingSelectionScroll = true
		}
		logic.updateEvents()
	}

	GridLayout {
		id: widgetGrid
		anchors.fill: parent
		anchors.leftMargin: popup.padding
		anchors.rightMargin: popup.padding
		anchors.bottomMargin: popup.padding
		anchors.topMargin: popup.topPadding
		columns: popup.twoColumns ? 2 : 1
		columnSpacing: popup.spacing
		rowSpacing: popup.spacing

		MonthView {
			id: monthView
			visible: showCalendar
			borderOpacity: plasmoid.configuration.monthShowBorder ? 0.25 : 0
			showWeekNumbers: plasmoid.configuration.monthShowWeekNumbers
			highlightCurrentDayWeek: plasmoid.configuration.monthHighlightCurrentDayWeek
			property int parseGeneration: 0
			property int parseChunkSize: 50

			Layout.column: popup.twoColumns && popup.showAgenda ? 1 : 0
			Layout.row: 0
			Layout.preferredWidth: popup.rightColumnWidth
			Layout.preferredHeight: !popup.showAgenda && popup.showCalendar
				? -1
				: (popup.twoColumns ? popup.bottomRowHeight : popup.singleColumnMonthViewHeight)
			Layout.maximumHeight: !popup.twoColumns && popup.showAgenda && popup.showCalendar
				? popup.singleColumnMonthViewHeight
				: -1
			Layout.fillWidth: true
			Layout.fillHeight: true

			// Component.onCompleted: {
			// 	today = new Date()
			// }

			function parseGCalEvents(data, onComplete) {
				if (!(data && data.items)) {
					if (typeof onComplete === "function") {
						onComplete()
					}
					return
				}
				var generation = ++monthView.parseGeneration
				var items = data.items
				var itemIndex = 0
				var dayCount = monthView.daysModel.count
				if (!dayCount) {
					if (typeof onComplete === "function") {
						onComplete()
					}
					return
				}
				var firstDayData = monthView.daysModel.get(0)
				var firstDayDate = new Date(firstDayData.yearNumber, firstDayData.monthNumber - 1, firstDayData.dayNumber)
				var dayEvents = []
				for (var day = 0; day < dayCount; day++) {
					dayEvents.push([])
				}

				function gridUnchanged() {
					if (monthView.daysModel.count !== dayCount) {
						return false
					}
					var first = monthView.daysModel.get(0)
					return !!first && first.yearNumber === firstDayData.yearNumber
						&& first.monthNumber === firstDayData.monthNumber
						&& first.dayNumber === firstDayData.dayNumber
				}

				function processChunk() {
					if (generation !== monthView.parseGeneration || !gridUnchanged()) {
						if (typeof onComplete === "function") {
							onComplete()
						}
						return
					}
					var end = Math.min(itemIndex + monthView.parseChunkSize, items.length)
					for (; itemIndex < end; itemIndex++) {
						var range = CalendarDelta.eventDayRange(items[itemIndex], firstDayDate, dayCount)
						if (!range) {
							continue
						}
						for (var dayIndex = range.startIndex; dayIndex <= range.endIndex; dayIndex++) {
							dayEvents[dayIndex].push(items[itemIndex])
						}
					}

					if (itemIndex < items.length) {
						Qt.callLater(processChunk)
						return
					}

					// Only update days whose events actually changed. Clearing every
					// day first made all calendar badges disappear and reappear.
					CalendarDelta.applyDayUpdates(monthView.daysModel, dayEvents)
					if (typeof onComplete === "function") {
						onComplete()
					}
				}

				processChunk()
			}

			onDayDoubleClicked: function(dayData) {
				var date = new Date(dayData.yearNumber, dayData.monthNumber-1, dayData.dayNumber)
				// logger.debug('Popup.monthView.onDoubleClicked', date)
				var doubleClickOption = plasmoid.configuration.monthDayDoubleClick

				switch (doubleClickOption) {
					case 'GoogleCalWeb':
						Shared.openGoogleCalendarNewEventUrl(date)
						return
					default:
						return
				}
			}
		} // MonthView

		AgendaView {
			id: agendaView
			visible: showAgenda

			Layout.column: 0
			Layout.row: popup.twoColumns || !popup.showCalendar ? 0 : 1
			Layout.preferredWidth: popup.leftColumnWidth
			Layout.preferredHeight: popup.bottomRowHeight
			Layout.fillWidth: true
			Layout.fillHeight: true

			onNewEventFormOpened: function(agendaItem, calendarSelector) {
				// logger.debug('onNewEventFormOpened')
				var selectedCalendarId = ""
				if (plasmoid.configuration.agendaNewEventRememberCalendar) {
					selectedCalendarId = plasmoid.configuration.agendaNewEventLastCalendarId
				}
				var calendarList = eventModel.getCalendarList()
				calendarSelector.populate(calendarList, selectedCalendarId)
			}
			onSubmitNewEventForm: function(calendarId, date, text) {
				logger.debug('onSubmitNewEventForm', calendarId)
				eventModel.createEvent(calendarId, date, text)
			}

			MessageWidget {
				id: errorMessageWidget
				anchors.left: parent.left
				anchors.bottom: parent.bottom
				anchors.right: parent.right
				anchors.leftMargin: UI.Theme.padding
				anchors.bottomMargin: UI.Theme.padding
				anchors.rightMargin: UI.Theme.padding
				text: logic.currentErrorMessage
			}
		} // AgendaView
	} // GridLayout

	function showError(msg) {
		errorMessageWidget.warn(msg)
	}

	function clearError() {
		errorMessageWidget.close()
	}

	Timer {
		id: updateUITimer
		interval: 100
		onTriggered: popup.updateUI()
	}
	function deferredUpdateUI() {
		updateUITimer.restart()
	}

	function updateUI() {
		// logger.debug('updateUI')
		if (updateUITimer.running) {
			updateUITimer.running = false
		}

		// Refreshing data must keep the agenda where the user scrolled. Only
		// an explicit selection or an opted-in month change moves the view.
		var scrollAnchor = showAgenda ? agendaView.captureScrollAnchor() : null
		var token = ++refreshToken
		var pendingParsers = 2
		function refreshFinished() {
			if (token !== refreshToken) {
				return
			}
			pendingParsers -= 1
			if (pendingParsers > 0) {
				return
			}
			if (pendingSelectionScroll) {
				pendingSelectionScroll = false
				if (agendaScrollOnSelect) {
					agendaView.scrollToDate(selectedDate)
				}
			} else {
				agendaView.restoreScrollAnchor(scrollAnchor)
			}
		}
		agendaModel.parseGCalEvents(eventModel.eventsData, refreshFinished)
		monthView.parseGCalEvents(eventModel.eventsData, refreshFinished)
	}
}
