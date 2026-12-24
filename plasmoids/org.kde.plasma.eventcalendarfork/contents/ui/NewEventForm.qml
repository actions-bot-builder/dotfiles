// Plasma exposes context properties (plasmoid, config, i18n, ...) at runtime; qmllint lints the file standalone.
// qmllint disable unqualified
import QtQuick
import QtQuick.Layouts
import CommonUi 1.0 as UI

Loader {
	id: newEventForm
	active: false
	visible: active

	sourceComponent: Component {
		RowLayout {
			spacing: 4 * Screen.devicePixelRatio

			UI.CheckBox {
				Layout.alignment: Qt.AlignHCenter | Qt.AlignTop
				Layout.preferredHeight: calendarSelector.implicitHeight
				enabled: false
				visible: calendarSelector.selectedIsTasklist
			}

			Rectangle {
				Layout.preferredWidth: appletConfig.eventIndicatorWidth
				Layout.fillHeight: true
				color: calendarSelector.selectedCalendar && calendarSelector.selectedCalendar.backgroundColor || UI.Theme.text
			}

			ColumnLayout {
				spacing: 10 * Screen.devicePixelRatio

				Component.onCompleted: {
					newEventText.forceActiveFocus()
					newEventFormOpened(model, calendarSelector)
				}
				CalendarSelector {
					id: calendarSelector
					Layout.fillWidth: true
				}

				RowLayout {
					UI.TextField {
						id: newEventText
						Layout.fillWidth: true
						placeholderText: i18n("Eg: 9am-5pm Work")
						onAccepted: {
							var calendarEntry = calendarSelector.model[calendarSelector.currentIndex]
							// calendarId = calendarId.calendarId ? calendarId.calendarId : calendarId
							var calendarId = calendarEntry.calendarId
							if (calendarId && date && text) {
								submitNewEventForm(calendarId, date, text)
								text = ''
							}
						}
						Keys.onEscapePressed: newEventForm.active = false
					}
				}
			}

		}
	}
}
